#pragma once
// O(1) reverse index from target key -> hating NPC actors for `aoc::world::NpcAggro`.
//
// `NpcAggro::hated_by_any(key)` is called hundreds to thousands of times per
// second (in `replicate_player_combat_flags`, `regenerate_character`,
// `drain_held_costs`, `end_rest_if_broken`, and `EffectEngine::use_of`).
// Without a reverse index, each call walks `std::map<uint64_t, NpcFight> fights_`
// and performs an `std::map<std::string>` lookup per fighting creature
// (~150k-300k string comparisons/sec at 174 players).
//
// `HateReverseIndex` maintains the exact set of `(actor, target_key)` pairs
// currently present on any creature's hate map so `hated_by_any(key)` is O(1)
// and `actors_hating(key)` is O(k) in deterministic ascending actor order.

#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

/// Bidirectional index between hating NPC actor GUIDs and hated target keys.
class HateReverseIndex final {
public:
    /// Records that `actor` now holds `key` on its hate map. Idempotent.
    void add(uint64_t actor, const std::string& key);

    /// Records that `actor` no longer holds `key` on its hate map. Idempotent.
    void remove(uint64_t actor, const std::string& key);

    /// Removes every target entry owned by `actor` (on `forget` / `calm`).
    void remove_actor(uint64_t actor);

    /// Removes `key` from every actor (on `forget_player`).
    void remove_target(const std::string& key);

    /// Clears all indexed entries.
    void clear();

    /// Returns true iff at least one creature currently has `key` on its hate map. O(1).
    bool hated_by_any(const std::string& key) const noexcept;

    /// Returns every creature actor GUID holding `key`, sorted ascending. O(k).
    std::vector<uint64_t> actors_hating(const std::string& key) const;

    /// Number of distinct target keys currently hated by at least one creature.
    size_t target_count() const noexcept { return actors_by_target_.size(); }

private:
    std::unordered_map<std::string, std::set<uint64_t>> actors_by_target_;
    std::unordered_map<uint64_t, std::vector<std::string>> targets_by_actor_;
};

}  // namespace aoc::world
