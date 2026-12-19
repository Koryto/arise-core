#pragma once
// A node's experience and what it means: the thresholds between levels, the level cap, and the percent
// idx 28 (NodePercentLevelCompleteFastMap) shows toward the next level. Rules only; the stored amount is
// features/nodes/storage/node_experience_store.h, the live cache NodeLevels (features/nodes/net/node_levels.h).
//
// What is evidenced and what is not (protocol notes "Node experience"):
//  - the thresholds, MaxNodeLevel and MaxNumOfMaxLevelNodes are the live CDO's values
//    (~/.local/share/aoc-re-exports/2026-09-30-live-exports/record_constants.json:
//    city_node_exp_to_level, max_node_level, vassalship_defs[0].max_num_of_max_level_nodes);
//  - that the array is CUMULATIVE (kThresholds[L] is the experience at which level L begins) is an inference
//    (PLAN.md P6, still unanswered): the array has one entry per ENodeLevel and entry 0 is 0, which a
//    per-level cost could not be;
//  - the replay's idx 28 (every Village at 100, every Town at 0, protocol notes:319-323) is what a
//    cap of 5 Towns and a percent that is 100 for a node waiting to level up and 0 at the maximum look like.
#include <algorithm>
#include <array>
#include <cstdint>

#include "features/live_rates/data/live_rates.h"

namespace aoc::world {

struct NodeExperience {
    // AoCRecordConstants.CityNodeExpToLevel, indexed by ENodeLevel 0 (Wilderness) .. 6 (Metropolis):
    // record_constants.json "city_node_exp_to_level".
    static constexpr std::array<int64_t, 7> kThresholds{0, 2636934, 10547736, 31643207, 73834150, 538730690, 1162745780};

    // AoCRecordConstants.MaxNodeLevel = Town (record_constants.json "max_node_level"; ENodeLevel 4,
    // client type layout).
    static constexpr uint8_t kMaxLevel = 4;

    // MaxLevelVassalshipDef.MaxNumOfMaxLevelNodes (record_constants.json vassalship_defs[0]): how many nodes
    // may stand at kMaxLevel at once; the replay holds exactly 5 Towns.
    static constexpr int kMaxLevelNodes = 5;

    // What a harvest and a kill earn their node is NOT fixed here: it is config/nodes.json's `experience` (NodeXpRules,
    // features/nodes/data/node_settings.h) -- the raw retail curve value (Harvest X=0 25, Base_Kill_Node_Activity 34
    // x the creature's reward multiplier) times the player-level modifier retail multiplies every node activity by
    // (docs/node-growth.md "The player-level modifier"). The flat 28 and 34 this header held were the post-modifier captures of
    // a level-10+ player.
    // A grant at this server's own rate (AOC_NODE_XP_RATE, docs/dev-settings.md; retail's is 1) and the operator's live factor
    // (world.live_rates xp_node, features/live_rates): `amount` x `rate` x factor, at most INT32_MAX. The thresholds above stay
    // retail's. While the active tuner steers xp_node its factor alone applies, without AOC_NODE_XP_RATE (owner decision
    // 2026-11-25: the tuner's rates must not multiply with ours).
    static int32_t scaled(int32_t amount, uint32_t rate) {
        if (aoc::live_rates::tuner_owns(aoc::live_rates::Rate::XpNode)) rate = 1;
        const int64_t product = aoc::live_rates::scaled(static_cast<int64_t>(amount) * rate, aoc::live_rates::Rate::XpNode);
        return product > INT32_MAX ? INT32_MAX : static_cast<int32_t>(product);
    }

    // The most experience a node keeps: what its last level takes (a node at the cap waits at 100 percent).
    static constexpr int64_t kCap = kThresholds[kMaxLevel];

    // idx 28's byte for a node at `level` holding `xp`: how far through the level it is, floored; 0 at the
    // maximum level (replay: every Town 0). Clamped, so a node whose level a game master set apart from its
    // experience reads 0 or 100, never outside.
    static uint8_t percent(uint8_t level, int64_t xp) {
        if (level >= kMaxLevel) return 0;
        const int64_t span = kThresholds[level + 1] - kThresholds[level];
        const int64_t into = std::clamp<int64_t>(xp - kThresholds[level], 0, span);
        return static_cast<uint8_t>(into * 100 / span);
    }

    // The experience a node whose level is set to `level` by hand holds: `xp` kept when it lies in the level's span, raised
    // to the level's threshold when below it (a node set to Village does not read as if it had earned nothing), and taken
    // back to the threshold when it already reaches the next level: one short of the next, the next grant levelled the node
    // again at once (Joeva, set to Crossroads by !nodelevel and back at Encampment 124 experience later, 2026-11-21).
    // From the maximum level up, the cap.
    static int64_t clamp_to_level(uint8_t level, int64_t xp) {
        if (level >= kMaxLevel) return kCap;
        return xp >= kThresholds[level + 1] ? kThresholds[level] : std::max(xp, kThresholds[level]);
    }

    // The level a node at `level` holding `xp` reaches, one level at a time, given how many settlements already stand at
    // the maximum level; the Town cap (`max_level_nodes`, retail's MaxNumOfMaxLevelNodes; 0 lifts it) holds the node at
    // Village however much it holds, and `cap` -- one below a vassal's parent (Vassalship::level_cap) -- holds it there.
    // ELevelUpStatus (client type layout) names the refusals the client knows: these are
    // ViolatesSovereignMaxNodes and ViolatesSovereignLevel; AcquireVassalsFailed is NodeLevelService's (the region).
    static uint8_t level_after(uint8_t level, int64_t xp, int nodes_at_max_level, int max_level_nodes = kMaxLevelNodes,
                               uint8_t cap = kMaxLevel) {
        while (level < kMaxLevel && level < cap && xp >= kThresholds[level + 1]) {
            if (level + 1 == kMaxLevel && max_level_nodes > 0 && nodes_at_max_level >= max_level_nodes) break;
            ++level;
        }
        return level;
    }

    // Whether a node at `level` holding `xp` has earned its next level: what a refusal leaves at 100 percent.
    static bool waiting(uint8_t level, int64_t xp) { return level < kMaxLevel && xp >= kThresholds[level + 1]; }
};

}  // namespace aoc::world
