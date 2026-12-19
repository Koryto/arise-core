#include "features/combat/data/zone_tick_planner.h"

namespace aoc::combat {

ZoneTickPlan ZoneTickPlanner::plan(const world::LingeringZones& zones, world::ZoneClock::time_point now) {
    ZoneTickPlan out;
    for (const auto& zone : zones.all()) {
        if (!out.evaluate_expire_if && zone.visible(now) && !zone.record().expire_if.empty())
            out.evaluate_expire_if = true;
        if (!out.follow_owners && zone.record().follows_owner())
            out.follow_owners = true;
        if (!out.check_crossings && zone.watches_crossings())
            out.check_crossings = true;
        if (out.evaluate_expire_if && out.follow_owners && out.check_crossings)
            break;
    }
    return out;
}

bool ZoneTickPlanner::needs_pvp_force_capture(bool has_uncaptured_projectile,
                                              const world::LingeringZones& zones,
                                              world::ZoneClock::time_point now,
                                              std::string_view owner_hint) {
    if (has_uncaptured_projectile) return true;
    if (!owner_hint.empty()) return zones.has_uncaptured_pvp_force_for(owner_hint, now);
    return zones.has_uncaptured_pvp_force(now);
}

}  // namespace aoc::combat
