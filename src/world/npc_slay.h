#pragma once
// Which creature a GM's `!slay` may kill, and why not when none (docs/chat-commands.md).
//
// The command's one rule, out of GameServer (game_server_console.cpp) so a test can drive it: the subject is the
// creature the GM has selected, never the nearest one and never a player. A world creature counts as much as a
// GM spawn, so the world's bosses -- Tumok the Wretched, who regenerates faster than a GM can wound him -- are
// reachable (`!npchealth` acts on a GM's own spawn alone and never kills; `movement_subject`).
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::world {

class NpcCombatWorld;
struct NpcCombatant;

/// The creature to kill, or null and the reason it is not one.
struct SlayChoice {
    const NpcCombatant* creature = nullptr;
    std::string refusal;   // set when `creature` is null: what to tell the GM, changing nothing
};

/// `selected` is the actor the GM's client has targeted (ClientState::active_target), empty when none is.
/// `selected_is_wagon`: the server's caravans own that actor (a wagon's fall is CaravanService's, not a creature's).
/// Only a creature of the combat world, alive and attackable, is chosen; a player is never in that world.
SlayChoice choose_slay_target(const NpcCombatWorld& world, std::optional<uint64_t> selected, bool selected_is_wagon);

}  // namespace aoc::world
