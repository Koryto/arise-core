// The MoveSpeedMult the wander's path check strides at (world/move_speed_memo.h; #46, cause (a) of the stops): kept for a run of
// checks, but only for the creature it was read for. `reroll_population_actor` (monster_population.inl) replaces the combatant
// of an actor with a new class, level and rank under the same guid; a rank 3 wanderer (MoveSpeedMult 1.35) that dies and
// rerolls into rank 0 (1.05) must not stride at 1.35 x until another creature's checks replace the entry.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/monster_definition.h"
#include "world/move_speed_memo.h"
#include "world/npc_combat.h"

#include <cassert>
#include <iostream>
#include <memory>
#include <utility>

using namespace aoc::world;

namespace {

NpcCombatant creature(uint64_t guid, const char* archetype, int32_t level, int32_t rank,
                      std::shared_ptr<const MonsterDefinition> definition = nullptr) {
    NpcCombatant npc;
    npc.actor_guid = guid;
    npc.archetype = archetype;
    npc.level = level;
    npc.elite_rank = rank;
    npc.monster_definition = std::move(definition);
    return npc;
}

}  // namespace

int main() {
    const auto definition = std::make_shared<MonsterDefinition>();
    MoveSpeedMemo memo;
    const auto wanderer = creature(77, "Goblin_Gravehide", 12, 3, definition);
    assert(!memo.find(wanderer));
    memo.remember(wanderer, 1.35f);
    // The run of checks one generation asks: the same creature, again and again, finds the entry.
    assert(memo.find(wanderer) && *memo.find(wanderer) == 1.35f);
    std::cout << "A run of checks of one creature finds its entry\n";
    {
        // Rank 3 dies and rerolls into rank 0 under the same guid: the entry is not its.
        auto rerolled = wanderer;
        rerolled.elite_rank = 0;
        assert(rerolled.actor_guid == wanderer.actor_guid && !memo.find(rerolled));
        // Its speed is its own, not the dead rank 3's.
        memo.remember(rerolled, 1.05f);
        assert(memo.find(rerolled) && *memo.find(rerolled) == 1.05f);
        std::cout << "A reroll under the same guid at another rank strides at its own speed\n";
    }
    {
        // Every other input of the speed: level, class definition, archetype. The entry held is the rerolled creature's.
        const auto base = creature(77, "Goblin_Gravehide", 12, 0, definition);
        memo.remember(base, 1.05f);
        assert(memo.find(base));
        auto leveled = base;
        leveled.level = 13;
        assert(!memo.find(leveled));   // a GM level change under the same guid
        auto reclassed = base;
        reclassed.monster_definition = std::make_shared<MonsterDefinition>();
        assert(!memo.find(reclassed));   // another class's weights and scaling
        auto renamed = base;
        renamed.archetype = "Goblin_Shaman";
        assert(!memo.find(renamed));
        auto unclassed = base;
        unclassed.monster_definition = nullptr;
        assert(!memo.find(unclassed));
        // The entry is for these inputs, not for a guid: another creature of the same kind shares it.
        auto sibling = base;
        sibling.actor_guid = 78;
        assert(memo.find(sibling) && *memo.find(sibling) == 1.05f);
        std::cout << "Level, class and archetype each make a different entry; the guid does not\n";
    }
    std::cout << "All move speed memo tests passed\n";
    return 0;
}
