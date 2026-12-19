#pragma once
// One native FHitInst contains all recipients of a montage hit. The pending
// landing queue stores them separately; hit-owned reactions still run once
// with that complete recipient count (Inciting Strikes' Courage).
#include "world/npc_effect_context.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace aoc::net {

struct ApplyingHitGroup {
    aoc::world::ReactionEvent event;
    std::vector<uint64_t> targets;
    // Actual per-target results remain separate from the once-per-hit applying phase.
    std::vector<aoc::world::ReactionEvent> contacts;
};

class ApplyingHitGroups {
public:
    // redirect_entries is the total admitted shares for this original
    // target. Repeated callbacks retain the largest supplied total.
    void add(const std::string& owner, uint64_t ability, uint32_t instance, int firing,
             int projectile, const aoc::world::ReactionEvent& event, uint64_t target,
             size_t redirect_entries = 0);
    std::vector<ApplyingHitGroup> take(const std::string& owner);
    void forget(const std::string& owner);

private:
    struct PendingGroup {
        ApplyingHitGroup hit;
        // Total entries actually appended for each original recipient.
        // A later callback can supply its completed total without counting
        // the original or any already reported shares twice.
        std::map<uint64_t, size_t> redirects;
    };
    using Key = std::tuple<uint64_t, uint32_t, uint64_t, int, int>;
    std::map<std::string, std::map<Key, PendingGroup>> owners_;
};

} // namespace aoc::net
