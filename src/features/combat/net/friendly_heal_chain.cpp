#include "features/combat/net/friendly_heal_chain.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::net {

FriendlyHealChain::FriendlyHealChain(std::vector<FriendlyHealTarget> targets, aoc::abilities::RecursionCaps caps,
        FriendlyHealPriorityOf priority)
    : targets_(std::move(targets)), caps_(std::move(caps)), priority_(std::move(priority)) {}

int FriendlyHealChain::continue_after(uint64_t initial,
        const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
        const std::function<void(uint64_t, int, uint64_t)>& land) {
    const auto first = std::find_if(targets_.begin(), targets_.end(),
                                    [initial](const auto& target) { return target.actor == initial; });
    // A missing finite use limit is not permission to recurse forever.
    if (first == targets_.end() || !caps_.max_global || *caps_.max_global <= 0) return 0;
    tally_ = {};
    tally_.per_actor[initial] = 1;
    tally_.total = 1;
    spread(*first, reaches, land);
    return tally_.total - 1;
}

void FriendlyHealChain::spread(const FriendlyHealTarget& origin,
        const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
        const std::function<void(uint64_t, int, uint64_t)>& land) {
    // Reviewed priority callers need no final crowd scan once the finite use budget is spent.
    // Keep other callers' callback timing unchanged.
    if (priority_ && caps_.max_global && tally_.total >= *caps_.max_global) return;
    const auto order = order_friendly_targets(targets_, origin, reaches, priority_);
    std::vector<uint64_t> actors;
    for (const auto i : order) actors.push_back(targets_[i].actor);
    aoc::abilities::land_capped(actors, caps_, tally_, [](size_t) { return true; },
        [&](size_t i) -> std::optional<std::function<void()>> {
            const auto target = targets_[order[i]];
            return [&, target] {
                land(target.actor, tally_.total - 1, origin.actor);
                spread(target, reaches, land);
            };
        });
}

}  // namespace aoc::net
