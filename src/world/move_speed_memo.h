#pragma once
// The creature's own `MoveSpeedMult` as the wander's path check reads it, kept for the run of checks one generation asks
// (docs/creature-ambient-walk.md, "Generation"). Reading the base builds the creature's whole stat sheet
// (`GameServer::move_speed_mult_base`, net/game_server/npc_movement.inl), and a generation asks up to 120 checks of one
// creature in a row; the walker keeps its own for the same reason (`NpcWalker::move_speed_base`: 5 % of the combat thread
// when every step read it).
#include "world/npc_combat.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace aoc::world {

/// The last `MoveSpeedMult` read and what it was read for. It is kept for the creature's stat inputs, not for its guid:
/// the speed is a function of the archetype, level, elite rank and class definition alone (`move_speed_mult_base` reads
/// no more), so a reroll under the same guid (`reroll_population_actor` replaces the combatant of an actor with a new
/// class, level and rank), a GM level change or a class change finds no entry, and two creatures of one kind share it.
/// The key (`Entry`, `find`, `remember`) is the fields `move_speed_mult_base` reads: an input added there belongs in the key too.
class MoveSpeedMemo {
public:
    /// The remembered speed when it was read for exactly `npc`'s archetype, level, elite rank and class definition.
    std::optional<float> find(const NpcCombatant& npc) const;

    /// Remember `speed` as `npc`'s, replacing the one entry held.
    void remember(const NpcCombatant& npc, float speed);

private:
    struct Entry {
        std::string archetype;
        int32_t level = 0;
        int32_t elite_rank = 0;
        // Held, not just compared, so the address it is known by cannot be given to a later definition while it is remembered.
        std::shared_ptr<const MonsterDefinition> definition;
        float speed = 1.0f;
    };
    std::optional<Entry> last_;
};

}  // namespace aoc::world
