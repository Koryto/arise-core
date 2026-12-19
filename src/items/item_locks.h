#pragma once
// A dead mount's item lock, as retail writes it onto the item
// (docs/mounts.md, "Health"). Header-only and std-only.
//
// Retail: when a mount dies its server sends the owner's server
// InterServerReceivePersistedMountData (APlayerCharacter, protocol-ref), which
// finds the item by its GUID and, the persisted Health being at or under 0,
// sets the item's SynchronizedTimestamp to now (protocol-ref-protocol-ref) and
// its LockExpiration to now + GetMountSelfReviveCooldown() (600 s,
// protocol-ref-protocol-ref), then writes the item back into its storage. The
// client draws a "Reviving" overlay on the item's icon while LockExpiration
// is ahead of its own UTC clock and counts it down in the tooltip
// (UItemIcon::SetItem protocol-ref, its refresh protocol-ref-protocol-ref).
// Retail's dead Wolf shows both: LockExpiration 1769640936, SynchronizedTimestamp
// 1769640336 (aoc_tank_mounts_20260203_222324 pkt 219).
//
// This server keeps a mount's health in memory (GameServer::mount_vitals_), so
// the lock is kept here beside it, by the item instance's four words (the
// CharacterGuidCodec::parse of the item's id, as GameServer::item_instance_guid
// gives the summon), and stamped onto the item wherever it is written to the
// wire (ItemInstanceCodec::from_owned) while it runs. Process-wide, with its
// own lock: the codec is called from every thread that delivers an item. Lost
// with a server restart, as the mount's health is (migration 103 would keep
// both on the item).
#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>

namespace aoc::items {

/// Unix seconds, both: what the item's LockExpiration and SynchronizedTimestamp say.
struct ItemLock {
    int64_t expiration = 0;
    int64_t synchronized = 0;
};

class ItemLocks {
public:
    using Instance = std::array<uint32_t, 4>;

    static ItemLocks& instance() {
        static ItemLocks locks;
        return locks;
    }

    /// The item `item` is locked until `lock.expiration`. A zero instance (an item the store named none for, a GM's
    /// summon) is ignored. Locks already over are forgotten on the way.
    void set(const Instance& item, ItemLock lock, int64_t now) {
        if (item == Instance{}) return;
        std::lock_guard<std::mutex> guard(mutex_);
        for (auto it = locks_.begin(); it != locks_.end();) it = it->second.expiration <= now ? locks_.erase(it) : ++it;
        locks_[item] = lock;
    }
    void clear(const Instance& item) {
        std::lock_guard<std::mutex> guard(mutex_);
        locks_.erase(item);
    }
    /// The lock on `item` while it runs at `now`; none once it is over (the client hides the overlay then too).
    std::optional<ItemLock> running(const Instance& item, int64_t now) const {
        if (item == Instance{}) return std::nullopt;
        std::lock_guard<std::mutex> guard(mutex_);
        const auto it = locks_.find(item);
        if (it == locks_.end() || it->second.expiration <= now) return std::nullopt;
        return it->second;
    }
    bool empty() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return locks_.empty();
    }
    /// Everything forgotten (tests: the store is the process's).
    void clear_all() {
        std::lock_guard<std::mutex> guard(mutex_);
        locks_.clear();
    }

private:
    mutable std::mutex mutex_;
    std::map<Instance, ItemLock> locks_;
};

}  // namespace aoc::items
