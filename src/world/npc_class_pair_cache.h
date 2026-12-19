#pragma once
// Fast pointer-pair cache for pairwise MonsterDefinition relationship lookups
// (such as IsEnemy in npc_guards.cpp and IsFriendly in npc_attacks.cpp) in the
// common case where neither spawn carries per-spawn alignment overrides.
//
// Storing both class_path strings beside the cached value preserves catalog-reload
// safety if a reloaded MonsterDefinition reuses a freed address (matching
// NpcCombatScope in npc_guards.inl), while eliminating per-lookup heap string
// allocations from spawn_side_key().

#include "world/monster_definition.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>

namespace aoc::world {

template <typename Value>
class NpcClassPairCache {
public:
    /// Returns a pointer to the cached value when both definitions still match
    /// their recorded class paths, or nullptr on a miss (or address reuse).
    const Value* find(const MonsterDefinition& a, const MonsterDefinition& b) const {
        const auto it = entries_.find(PairKey{&a, &b});
        if (it == entries_.end()) return nullptr;
        if (it->second.class_a != a.class_path || it->second.class_b != b.class_path) return nullptr;
        return &it->second.value;
    }

    /// Inserts or replaces the cached value for `(a, b)` and returns a reference to it.
    const Value& put(const MonsterDefinition& a, const MonsterDefinition& b, Value value) {
        auto& slot = entries_[PairKey{&a, &b}];
        slot.class_a = a.class_path;
        slot.class_b = b.class_path;
        slot.value = std::move(value);
        return slot.value;
    }

    void clear() { entries_.clear(); }
    size_t size() const { return entries_.size(); }

private:
    struct PairKey {
        const MonsterDefinition* a = nullptr;
        const MonsterDefinition* b = nullptr;
        bool operator==(const PairKey& o) const = default;
    };
    struct PairHash {
        size_t operator()(const PairKey& k) const noexcept {
            const auto ha = std::hash<const void*>{}(k.a);
            const auto hb = std::hash<const void*>{}(k.b);
            return ha ^ (hb + 0x9e3779b97f4a7c15ULL + (ha << 6) + (ha >> 2));
        }
    };
    struct Entry {
        std::string class_a;
        std::string class_b;
        Value value{};
    };
    std::unordered_map<PairKey, Entry, PairHash> entries_;
};

}  // namespace aoc::world
