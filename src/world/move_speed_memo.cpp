#include "world/move_speed_memo.h"

#include <utility>

namespace aoc::world {

std::optional<float> MoveSpeedMemo::find(const NpcCombatant& npc) const {
    if (!last_) return std::nullopt;
    const Entry& e = *last_;
    if (e.level != npc.level || e.elite_rank != npc.elite_rank || e.definition != npc.monster_definition ||
        e.archetype != npc.archetype)
        return std::nullopt;
    return e.speed;
}

void MoveSpeedMemo::remember(const NpcCombatant& npc, float speed) {
    Entry entry;
    entry.archetype = npc.archetype;
    entry.level = npc.level;
    entry.elite_rank = npc.elite_rank;
    entry.definition = npc.monster_definition;
    entry.speed = speed;
    last_ = std::move(entry);
}

}  // namespace aoc::world
