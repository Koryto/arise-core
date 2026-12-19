#pragma once
// The area test `GameServer::players_in_area` asks of each player, and the target-mask gate it asks once, apart
// from the party and catalog reads, so a test can drive them. `GameServer::allies_in_area`, which walks the
// creatures of the same area, asks the same gate.

#include "abilities/targeting_catalog.h"
#include "world/relationships.h"

#include <cstdint>
#include <vector>

namespace aoc::abilities {

// Whether a player at (dx, dy) from the caster, the caster facing facing_deg, stands in any volume of the area.
bool area_contains_player(const std::vector<AbilityReach>& area, double dx, double dy, double facing_deg);

// Whether a record's targets name other players at all: Ally or Party set, Enemy absent. Asked by both walks of an
// area, `players_in_area` and `allies_in_area`; the per-candidate test that follows is `aoc::world::hit_is_for`.
bool area_names_players(uint8_t targets);

}  // namespace aoc::abilities
