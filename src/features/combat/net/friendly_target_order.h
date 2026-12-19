#pragma once
// Native targeting Sorting shared by friendly delivery paths.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace aoc::abilities { struct TargetSorting; }
namespace aoc::stats { class StatDesignData; }
namespace aoc::world { struct EffectTargetView; struct EffectUse; }

namespace aoc::net {

struct FriendlyHealTarget;

struct FriendlyHealPriority {
    size_t tier = 0;
    // Higher first. Score is the native signed int32, while Distance is
    // minus the native float32 distance; both fit exactly in a double.
    double score = 0;
};

using FriendlyHealPriorityOf = std::function<std::optional<FriendlyHealPriority>(
    const FriendlyHealTarget&, const FriendlyHealTarget&)>;

// Indices into targets. With no priority callback, preserves the chain's
// pre-existing nearest/actor-id policy. Native equal-score query/sort ties
// are unproved: the reviewed path preserves input order for those ties.
std::vector<size_t> order_friendly_targets(const std::vector<FriendlyHealTarget>& targets,
    const FriendlyHealTarget& origin,
    const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
    const FriendlyHealPriorityOf& priority = {});

// Score takes the first matching Filter tier. Its empty filter is true and
// empty score is zero. Distance and None ignore those expression fields,
// as their native branches do. Unsupported methods/functions refuse loudly.
// Formula sorting receives the actual instigator stats/position and recipient candidate through use.
std::optional<FriendlyHealPriority> friendly_target_priority(
    const std::vector<aoc::abilities::TargetSorting>& rules,
    const FriendlyHealTarget& source, const FriendlyHealTarget& target,
    const aoc::world::EffectTargetView& view, const aoc::stats::StatDesignData& design,
    const aoc::world::EffectUse* use = nullptr);

}  // namespace aoc::net
