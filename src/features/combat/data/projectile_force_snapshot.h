#pragma once
#include <chrono>
#include <optional>

namespace aoc::abilities { struct AbilityDefinition; }

namespace aoc::combat {

// Known projectile sources cache the launch flag for every class: DefaultCombat.ini:2 sets
// bCachePvpForceFlagOnProjectiles=True. The caller still requires an actual projectile.
bool projectile_caches_pvp_force(const abilities::AbilityDefinition* ability);

// Keep flight duration from the original use; capture only after launch.
void capture_projectile_force(std::optional<bool>& captured, std::optional<double> flight_seconds,
    std::chrono::steady_clock::time_point due, std::chrono::steady_clock::time_point now, bool current);

}  // namespace aoc::combat
