#include "features/combat/data/zone_actor_receipt.h"

namespace aoc::combat {

bool remember_zone_actor(const ZoneActorReceipt& completed, uint64_t current_ticket,
                         bool connected, const std::map<uint64_t, uint32_t>& shown,
                         std::map<uint64_t, uint64_t>& opened) {
    if (!connected || completed.ticket != current_ticket || !completed.actor) return false;
    const auto found = shown.find(completed.instance);
    if (found == shown.end() || found->second != completed.channel) return false;
    opened[completed.instance] = completed.actor;
    return true;
}

}  // namespace aoc::combat
