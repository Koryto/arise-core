#include "features/nodes/data/caravan_node_boons.h"

#include "abilities/effect_record_catalog.h"
#include "world/road_network.h"

#include <string_view>

namespace aoc::world {

namespace {
// The stat the Caravan boons add to: the base term of Caravan_MoveSpeed (240 x Base x BaseMod) and Caravan_MoveSpeedWater
// (120 x Base x BaseMod), design/stat-definitions.json; StatMod_SupportBuilding_NonCombat_CaravanSpeed_Small is +0.1 on it
// (design/effect-records.json "magnitudes").
constexpr std::string_view kBaseModStat = "Caravan_MoveSpeedBaseMod";
// ENodeReputationRank Peasant: the lowest rank, which every character has.
constexpr uint8_t kAnyRank = 0;
}  // namespace

CaravanNodeBoons caravan_node_boons(int64_t node, const std::vector<NodeBoonEffect>& zoi_effects,
                                    const abilities::EffectRecordCatalog& records) {
    CaravanNodeBoons out;
    out.node = node;
    if (!node) return out;
    for (const auto& entry : zoi_effects) {
        if (entry.characters || entry.citizen_only || entry.min_rank != kAnyRank) continue;
        if (!records.find_by_id(entry.effect)) continue;
        out.effects.push_back(entry.effect);
        out.base_mod += stat_bonus(records, entry.effect, kBaseModStat);
    }
    return out;
}

}  // namespace aoc::world
