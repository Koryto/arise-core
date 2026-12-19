#include "features/combat/data/zone_expiry_gate.h"

namespace aoc::combat {

bool ZoneExpiryGate::awaiting_init_hit(std::string_view expire_if,
                                       uint64_t zone_ability_id,
                                       std::span<const PendingHitRef> pending_hits) {
    if (expire_if.empty() || zone_ability_id == 0) return false;
    for (const auto& hit : pending_hits) {
        if (hit.ability_id == zone_ability_id && hit.on_self) return true;
    }
    return false;
}

}  // namespace aoc::combat
