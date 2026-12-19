// Holds the bodies moved out of granted_passives.h.
// The header's own file comment explains the thing.
#include "net/character/granted_passives.h"

namespace aoc::net {

std::set<uint64_t> settle_passives(bool dead, const std::set<uint64_t>& wanted,
                                   std::set<uint64_t> standing,
                                   const std::function<bool(uint64_t)>& grant,
                                   const std::function<void(uint64_t)>& revoke) {
    if (dead) return standing;
    for (const auto effect : wanted)
        if (!standing.count(effect) && grant(effect)) standing.insert(effect);
    for (auto it = standing.begin(); it != standing.end();) {
        if (wanted.count(*it)) { ++it; continue; }
        revoke(*it);
        it = standing.erase(it);
    }
    return standing;
}

std::set<uint64_t> settle_set_bonus(bool dead, bool stale, const std::set<uint64_t>& wanted,
                                    std::set<uint64_t> standing,
                                    const std::function<bool(uint64_t)>& grant,
                                    const std::function<void(uint64_t)>& revoke) {
    if (dead) return standing;
    if (stale) {
        // All off before any goes on, so no effect reads the amount of another from the old gear.
        for (const auto effect : standing) revoke(effect);
        standing.clear();
    }
    return settle_passives(dead, wanted, std::move(standing), grant, revoke);
}

}  // namespace aoc::net
