#pragma once
// What the server knows of an online character's stored inventory, so an action reads its staged copy from memory
// instead of loading two tables (docs/persistence.md "Inventory cache").
//
// The database stays the one authority. An entry is
//   - attached at login (`attach`) and empty until the first load fills it from the database,
//   - replaced ONLY by `put` with the snapshot a successful commit stored (revision = the one item.replace_inventory
//     returned) or that a load just read,
//   - emptied by `invalidate` when the database said AR002 (someone else wrote the row), and
//   - dropped at logout (`detach`).
// A character that is not attached is never cached: an offline character, a bot, the importer, every test that does
// not ask for it read and write the database exactly as before.
//
// Nothing here talks to the database and nothing hands out a reference: `get` returns a copy, so a staged change
// (InventorySession works on `inventory_`, a copy of it) can never reach an entry before the commit does.
#include "items/inventory.h"

#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace aoc::items {

class InventoryCache {
public:
    // A fresh entry for `owner`: whatever an earlier session left is gone, the next load reads the database.
    void attach(const std::string& owner) {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_[owner].reset();
    }
    void detach(const std::string& owner) {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.erase(owner);
    }
    // The entry stays attached, its snapshot goes: the next load reads the database.
    void invalidate(const std::string& owner) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = entries_.find(owner); it != entries_.end()) it->second.reset();
    }
    bool attached(const std::string& owner) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.contains(owner);
    }
    std::optional<InventorySnapshot> get(const std::string& owner) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(owner);
        return it == entries_.end() ? std::nullopt : it->second;
    }
    // The revision of the entry's snapshot; nullopt for an owner that is not attached or whose entry is empty.
    std::optional<uint64_t> revision(const std::string& owner) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(owner);
        if (it == entries_.end() || !it->second) return std::nullopt;
        return it->second->revision;
    }
    // Stores what the database holds for `stored.owner_id` now. Ignored for an owner that is not attached, and for a
    // revision older than the entry's (two writers finishing out of order must not turn the entry back; the later
    // save of a stale entry is AR002, which re-reads).
    void put(InventorySnapshot stored) {
        normalize(stored);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(stored.owner_id);
        if (it == entries_.end()) return;
        if (it->second && it->second->revision > stored.revision) return;
        it->second = std::move(stored);
    }

private:
    // What a load would read back for the snapshot that was saved: an empty origin is no origin (the columns are NULL
    // either way) and a resource bag with no cell has no row. The entry then equals the database, not merely
    // describes it.
    static void normalize(InventorySnapshot& snapshot) {
        const auto plain = [](ItemInstance& item) {
            if (item.crate && item.crate->crate_guid.empty() && !item.crate->node_purchased_from) item.crate.reset();
        };
        for (auto& [slot, item] : snapshot.backpack) plain(item);
        for (auto& [slot, item] : snapshot.equipment) plain(item);
        for (auto& [slot, item] : snapshot.quest) plain(item);
        for (auto it = snapshot.resource_bags.begin(); it != snapshot.resource_bags.end();) {
            for (auto& [slot, item] : it->second) plain(item);
            it = it->second.empty() ? snapshot.resource_bags.erase(it) : std::next(it);
        }
    }

    // ponytail: every game path (packet handlers, the combat tick, GM commands) already holds GameServer::client_mu_,
    // so this mutex only keeps the map itself sound for the few callers that may not (the console, tools). It is never
    // held across a database call. The ceiling is the single lock the whole server runs under; a per-character
    // lock replaces both when client_mu_ is split. Correctness against another writer never rests on it: the stored
    // revision does (AR002).
    mutable std::mutex mutex_;
    std::map<std::string, std::optional<InventorySnapshot>> entries_;
};

}  // namespace aoc::items
