#pragma once
// How one use's landings are laid out again: a held ability's loop played
// once per pass the key stays down, and the Salvo's one shot per stored
// charge. Both take the landings the animation named and add copies of
// them; neither knows the connection, the wire or the damage.
//
// Moved out of `GameServer` (features/combat/net/game_server_combat.cpp) so a
// test can drive the layout. The call site stamps what it needs onto the
// pending hits (`looped`, `released`) and takes the passes back on a release
// (`aoc::net::take_back_unreached`, net/connection/held_loop.h).

#include <vector>

#include "abilities/ability_catalog.h"
#include "abilities/timing_catalog.h"

namespace aoc::abilities {

/// A held ability that shoots inside its own loop, shooting for as long
/// as the key is down.
///
/// Ranger_Barrage's three releases -- 0.23, 0.31 and 0.39 s -- all sit
/// between its StartLoop (0.20) and its EndLoop (0.44), and the montage
/// plays that stretch again for as long as the key is held. Retail's
/// capture lands fifteen hits over a 1.5 s hold (ranger_skill_barrage);
/// this server landed the first pass's three and no more (reported live
/// 2026-09-22: "barrage only 1 projectile damages"). So every landing
/// inside the loop is laid out again for each further pass the longest
/// hold allows, each one stamped with when it is loosed, and a release
/// takes back the passes the key never reached
/// (`aoc::net::take_back_unreached`).
///
/// Lightning Strike's hold is a loop too, but its strike comes after it,
/// so nothing of it sits inside and it is left as it was.
void repeat_held_loop(const AbilityDefinition* definition, const AbilityTiming* timing, double play,
                      std::vector<AbilityEvent>& impacts);

/// One shot per charge spent, for the ability that spends them all
/// (`AbilityDefinition::spends_every_charge`, Ranger_Salvo): the
/// animation's own landing again for each, a tenth of a second apart so the
/// numbers come in as one burst rather than one number. `volley_shots` is
/// the charges the press found stored; one or none leaves `impacts` alone.
void repeat_volley(const AbilityDefinition* definition, int volley_shots, std::vector<AbilityEvent>& impacts);

}  // namespace aoc::abilities
