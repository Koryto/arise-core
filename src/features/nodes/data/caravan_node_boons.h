#pragma once
// What a node's standing buildings give a trade wagon in its zone of influence (docs/settlement-building-boons.md, "Caravan
// boons"): the ZOI effects whose classification is `Caravan` (FAreaOfInterestActorEffect.EffectClassifications), not
// `Character`. In the shipped data these are the Trade Bureau's Node_TradeBureau_Default_Caravan and its Market Manipulation
// expansion's Effect_SupportBuilding_NonCombat_CaravanSpeed_Small, each +0.1 on Caravan_MoveSpeedBaseMod. CaravanService puts
// the effects in the wagon's CurrentEffects and adds the sum to its speeds; this file only picks them. Pure: the caller hands
// the node's ZOI effects in (world::settlement_zoi_effects over GameServer::settlement_plots).
#include "features/commissions/data/mayor_node_reward_catalog.h"

#include <cstdint>
#include <vector>

namespace aoc::abilities {
class EffectRecordCatalog;
}

namespace aoc::world {

/// The Caravan boons a wagon standing in `node`'s zone of influence holds.
struct CaravanNodeBoons {
    int64_t node = 0;               // the node whose zone the wagon stands in, 0 where none
    std::vector<uint64_t> effects;  // the t4 FEffectRecords, in the order the settlement lists them
    double base_mod = 0;            // what they add to Caravan_MoveSpeedBaseMod, summed
    bool operator==(const CaravanNodeBoons&) const = default;
};

/// The Caravan-classified entries of `zoi_effects` (the node's settlement_zoi_effects) that any wagon holds: not citizen-only
/// and at the lowest MinimumReputationRank (Peasant), with a record `records` knows. A wagon has no citizenship or reputation
/// of its own, and every Caravan entry of the shipped data admits anyone once merged, so a narrower entry is left out rather
/// than judged on the driver. `base_mod` sums their plain Caravan_MoveSpeedBaseMod stat mods (world::stat_bonus).
CaravanNodeBoons caravan_node_boons(int64_t node, const std::vector<NodeBoonEffect>& zoi_effects,
                                    const abilities::EffectRecordCatalog& records);

}  // namespace aoc::world
