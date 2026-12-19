#include "features/roads/caravan_road.h"

#include "abilities/effect_record_catalog.h"

namespace aoc::world {

namespace {
// Caravan_MoveSpeedRoadMod: the stat the Road_Tn_Speed_Caravan magnitudes add to
// (design/effect-records.json "magnitudes", Road_T0_Speed_Caravan .. Road_T4_Speed_Caravan).
constexpr std::string_view kRoadModStat = "Caravan_MoveSpeedRoadMod";
}  // namespace

std::optional<CaravanRoad> caravan_road_at(const RoadNetwork& roads, const abilities::EffectRecordCatalog& records,
                                           double x, double y, double z, const RoadNetwork::LevelOf& level_of) {
    const auto hits = roads.hits(x, y, z, level_of, RoadClassification::Caravan);
    const auto mod_of = [&](uint64_t effect) { return stat_bonus(records, effect, kRoadModStat); };
    const RoadHit* best = best_road(hits, mod_of);
    if (!best || !best->buff) return std::nullopt;
    const double mod = mod_of(best->buff->effect);
    if (!records.find_by_id(best->buff->effect) || !(mod > 0.0)) return std::nullopt;
    return CaravanRoad{best->buff->effect, mod};
}

}  // namespace aoc::world
