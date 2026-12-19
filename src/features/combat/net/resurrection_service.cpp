#include "features/combat/net/resurrection_service.h"

#include <cmath>
#include <initializer_list>

namespace aoc::net {

ResurrectionService::ResurrectionService(IResurrectionSink& sink) : sink_(sink) {}

bool ResurrectionService::same_death(const ResurrectionPlayer& current, const ResurrectionPlayer& offered) {
    return current.dead && !current.respawning && current.character == offered.character
        && current.died_at == offered.died_at;
}

bool ResurrectionService::offer(const std::string& target, const std::array<uint32_t, 4>& caster_guid,
        const ResurrectionRatios& ratios, const std::string& source) {
    const auto current = sink_.player(target);
    if (!current || !current->dead || current->respawning) {
        forget(target);
        return false;
    }
    // Refuse malformed inputs instead of inventing a replacement ratio.
    for (const auto ratio : {ratios.health, ratios.mana, ratios.stamina})
        if (!std::isfinite(ratio) || ratio < 0 || ratio > 1) return false;
    if (ratios.health <= 0) return false;
    const auto previous = offers_.find(target);
    // PromptResurrect_Server, CL439850 protocol-ref:
    // an unanswered offer is replaced only by a higher HealthRatio.
    if (previous != offers_.end() && same_death(*current, previous->second.death)
        && previous->second.ratios.health >= ratios.health) return false;
    if (!sink_.prompt(target, caster_guid)) return false;
    offers_[target] = {*current, ratios, source};
    return true;
}

bool ResurrectionService::respond(const std::string& target, bool accepted) {
    const auto found = offers_.find(target);
    if (found == offers_.end()) return false;
    const auto offered = found->second;
    offers_.erase(found);
    const auto current = sink_.player(target);
    if (!accepted || !current || !same_death(*current, offered.death)) return false;
    // Client ResurrectAccept/Decline send this bool (CL439850
    // protocol-ref/protocol-ref). The server implementation is stripped;
    // this server owns the live offer and applies the exported ratios.
    return sink_.revive(target, offered.ratios, offered.source);
}

void ResurrectionService::forget(const std::string& target) { offers_.erase(target); }

}  // namespace aoc::net
