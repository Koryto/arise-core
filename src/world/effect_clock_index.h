#pragma once
// Min-heap next-wake scheduler for status-effect expiry and DoT/HoT tick clocks
// (`WorldState::{reap,due}_status_batch` and `NpcCombatWorld::{expired,due_ticks}`,
// called at 62.5 Hz inside `TickPart::Abilities`).
//
// Without a wake index, every 16 ms tick scans every seated player's full
// status-effect list (~400,000+ StatusEffect checks/sec at 174 players) and
// performs repeated `combatants_.find()` lookups across affected NPCs even on
// the >95% of ticks where zero expiries or periodic ticks are due.
//
// `EffectClockIndex` maintains two lazy-invalidated min-heaps keyed by an
// opaque `uint64_t` actor/session ID so quiet ticks return in O(1) after a
// single timestamp comparison, while due ticks pop only the ready keys in
// deterministic ascending key order.

#include "world/status_effects.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <queue>
#include <unordered_map>
#include <vector>

namespace aoc::world {

/// Earliest expiry and periodic-tick wake instants for one actor's effects.
struct EffectWake {
    std::optional<std::chrono::steady_clock::time_point> next_expiry;
    std::optional<std::chrono::steady_clock::time_point> next_tick;
};

/// Dual min-heap scheduler for status-effect expiries and periodic ticks.
class EffectClockIndex final {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    /// Computes the earliest expiry and periodic-tick wake instants for
    /// `effects` under liveness state `alive`.
    /// When `corpse_has_non_persisting_active` is true and `!alive`, schedules
    /// an immediate expiry wake so `Character::reap_status` strips sheet effects.
    static EffectWake compute_wake(const std::vector<StatusEffect>& effects,
                                   bool alive,
                                   bool corpse_has_non_persisting_active = false) noexcept;

    /// Replaces the scheduled expiry/tick wake times for `key`.
    /// Passing `std::nullopt` for both removes `key` from active tracking.
    void schedule(uint64_t key, EffectWake wake);

    /// Removes `key` from both wake heaps (lazy invalidation).
    void remove(uint64_t key);

    /// Clears all scheduled wakes and heap storage.
    void clear();

    /// Returns true iff at least one live key has an expiry wake `<= now`.
    /// Amortized O(1); discards stale heap tops automatically.
    bool has_due_expiry(TimePoint now);

    /// Returns true iff at least one live key has a periodic tick wake `<= now`.
    /// Amortized O(1); discards stale heap tops automatically.
    bool has_due_tick(TimePoint now);

    /// Pops and returns all keys whose latest expiry wake is `<= now`, sorted
    /// ascending and deduplicated. Popped keys' expiry wake is cleared until
    /// the caller re-schedules them after reaping.
    std::vector<uint64_t> pop_due_expiries(TimePoint now);

    /// Pops and returns all keys whose latest periodic tick wake is `<= now`,
    /// sorted ascending and deduplicated. Popped keys' tick wake is cleared
    /// until the caller re-schedules them after ticking.
    std::vector<uint64_t> pop_due_ticks(TimePoint now);

    /// Number of keys currently tracked with at least one pending wake.
    size_t tracked_count() const noexcept { return state_.size(); }

private:
    struct HeapEntry {
        TimePoint due{};
        uint64_t key = 0;
        uint64_t version = 0;

        bool operator>(const HeapEntry& other) const noexcept {
            if (due != other.due) return due > other.due;
            return key > other.key;
        }
    };

    struct KeyState {
        uint64_t expire_version = 0;
        uint64_t tick_version = 0;
        bool has_expire = false;
        bool has_tick = false;
    };

    using MinHeap = std::priority_queue<HeapEntry, std::vector<HeapEntry>, std::greater<HeapEntry>>;

    void prune_stale_expiries();
    void prune_stale_ticks();
    void maybe_compact();

    MinHeap expire_heap_;
    MinHeap tick_heap_;
    std::unordered_map<uint64_t, KeyState> state_;
    uint64_t next_version_ = 1;
};

}  // namespace aoc::world
