#include "world/lingering_zones.h"
#include "features/combat/data/projectile_force_snapshot.h"

namespace aoc::combat {

bool projectile_caches_pvp_force(const abilities::AbilityDefinition* ability) {
    return ability != nullptr;
}

void capture_projectile_force(std::optional<bool>& captured, std::optional<double> flight_seconds,
    std::chrono::steady_clock::time_point due, std::chrono::steady_clock::time_point now, bool current) {
    if (captured.has_value() || !flight_seconds) return;
    const auto fire_at = due - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(*flight_seconds));
    if (fire_at <= now) captured = current;
}

}  // namespace aoc::combat

namespace aoc::world {

void StandingZone::capture_pvp_force(ZoneClock::time_point now, bool value) {
    // CL439850 1460ACC70 reads the saved field flag (+518) when the
    // installed bCachePvpForceFlagOnLingeringZones setting is true: it is,
    // for every class's zone (docs/pvp-corruption.md, "Force flag caching").
    if (now >= placed_ && !pvp_force_.has_value()) pvp_force_ = value;
}

void LingeringZones::capture_pvp_force(const std::string& owner, ZoneClock::time_point now, bool value) {
    for (auto& zone : standing_)
        if (zone.owner() == owner) zone.capture_pvp_force(now, value);
}

}  // namespace aoc::world
