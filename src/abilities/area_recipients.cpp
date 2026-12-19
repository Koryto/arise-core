#include "abilities/area_recipients.h"

#include "abilities/volume_sweep.h"

namespace aoc::abilities {

bool area_contains_player(const std::vector<AbilityReach>& area, double dx, double dy, double facing_deg) {
    // A player is a point: no body slack. An area is measured at its own size, and always by facing.
    return inside_any_shape(area, dx, dy, facing_deg, 0.0, 1.0, true);
}

bool area_names_players(uint8_t targets) {
    namespace target = aoc::world::affected_target;
    return (targets & (target::kAlly | target::kParty)) && !(targets & target::kEnemy);
}

}  // namespace aoc::abilities
