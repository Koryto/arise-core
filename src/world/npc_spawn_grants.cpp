#include "world/npc_spawn_grants.h"

namespace aoc::world {

std::vector<NpcSpawnGrantResult> roll_spawn_grants(const NpcCombatPlan& plan, int level,
                                                   const std::function<double()>& draw,
                                                   const std::function<bool(uint64_t)>& has) {
    std::vector<NpcSpawnGrantResult> granted;
    const auto held = [&](uint64_t id) {
        if (has(id)) return true;
        for (const auto& g : granted)
            if (g.effect_id == id) return true;
        return false;
    };
    for (const auto& group : plan.spawn_grants) {
        if (group.ambusher) continue;   // AmbushEnd: no ambush-end hook yet
        if (group.min_level > 0 && level < group.min_level) continue;
        for (const auto& roll : group.rolls) {
            const bool passed = draw() < roll.chance;
            if (passed && !held(roll.effect_id)) granted.push_back({roll.effect_id, roll.stacks});
        }
        if (group.follow_effect && held(group.follow_needs) && !held(group.follow_unless))
            granted.push_back({group.follow_effect, 1});
    }
    return granted;
}

}  // namespace aoc::world
