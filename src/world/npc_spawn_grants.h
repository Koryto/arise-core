#pragma once
// The effects a creature's state tree applies to itself when it spawns (docs/creature-ai.md, W43;
// docs/open-defects.md, "Skeleton spawn trackers"): the skeletons' Skeleton_BlackLung_Tracker,
// Skeleton_SpiritOfTheUndying and Skeleton_ShieldEquipped, each an ApplyEffect task behind a Random in the
// tree's SpawnEffects group, and Enable Black Lung after them. Nothing here is a grant of the server's own: a
// plan with no `spawn_grants` rolls nothing.
//
// Read per spawn, for the non-ambusher branch only (ambush-end grants wait for an ambush-end hook the server does
// not have). Each roll is its own draw (INFERRED: a failed Random does not stop the tree from trying the next
// state). A group with `min_level` asks GetCharacterLevel(GetSelf()) >= it.
#include "world/creature_ai_records.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace aoc::world {

struct NpcSpawnGrantResult {
    uint64_t effect_id = 0;
    uint32_t stacks = 1;
};

/// The effects `plan` puts on a creature of `level` as it spawns, in tree order. `draw()` gives a uniform number
/// in [0, 1); `has(effect_id)` says whether the creature already holds the effect. Every roll draws, held or not
/// (the tree's Random states carry no HasEffect condition, and a skipped draw would move the later rolls' numbers);
/// an effect already held is just not granted again, and a follow-on reads what the rolls before it left.
std::vector<NpcSpawnGrantResult> roll_spawn_grants(const NpcCombatPlan& plan, int level,
                                                   const std::function<double()>& draw,
                                                   const std::function<bool(uint64_t)>& has);

}  // namespace aoc::world
