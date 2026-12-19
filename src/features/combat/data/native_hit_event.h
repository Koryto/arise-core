#pragma once
// Full native FHitInst target data is separate from the reaction's filtered
// actor list. Explicit opt-in only; see docs/tank-fixes.md.
#include "world/status_effects.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::combat {

struct NativeHitTarget {
    uint64_t actor = 0;
    bool valid = false; // Actual HitComp validity, not whether a view exists.
    uint8_t flags = 0;
    std::vector<std::pair<uint64_t, float>> stat_mods;
    // Empty with a requested stat means its effective result is unknown;
    // explicit zero is measured. A Miss with no requested mods is known0.
    std::vector<std::pair<uint64_t, float>> effective_stat_mods;
    std::optional<world::EffectTargetView> view;
};

struct NativeHitEvent {
    uint64_t instigator_actor = 0;
    uint64_t source_actor = 0;
    // Native order: originals, then appended Redirect entries. Repeated
    // actors remain separate entries, including a shared protector.
    std::vector<NativeHitTarget> targets;

    float stat_value(uint64_t stat, std::optional<uint64_t> actor = {}) const;
    std::optional<float> effective_stat_value(uint64_t stat, std::optional<uint64_t> actor = {}) const;
    uint8_t hit_flags(std::optional<uint64_t> actor = {}) const;
    std::optional<size_t> target_index(int64_t index) const;
    std::vector<uint64_t> reaction_actors() const;
};

} // namespace aoc::combat
