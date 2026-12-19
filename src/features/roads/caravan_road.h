#pragma once
// The road under a wagon, for Caravan_MoveSpeedRoadMod and the Road_Tn_Speed_Caravan effect the wagon shows
// (docs/mounts.md "Roads: caravans"). Pure: the same RoadNetwork the mounts are judged on (world/road_network.h), asked for the
// Caravan classification instead of the Mount one. CaravanService::refresh_road holds the wagon's state and the sends.
#include <cstdint>
#include <optional>

#include "world/road_network.h"

namespace aoc::world {

/// What a wagon on a road is given: the road's Road_Tn_Speed_Caravan record and what it adds to Caravan_MoveSpeedRoadMod
/// (0.5 / 0.75 / 1.0 / 1.25 / 1.5 for T0..T4: design/effect-records.json "magnitudes").
struct CaravanRoad {
    uint64_t effect = 0;
    double road_mod = 0;
};

/// The road at (x, y, z) a wagon takes: the highest Caravan_MoveSpeedRoadMod of the roads it is on, the nearer on a tie.
/// Empty off every road, where the road is off at its node's level, and where its appearance names no known Caravan
/// effect that adds to the stat (never a tier carried over from somewhere else).
std::optional<CaravanRoad> caravan_road_at(const RoadNetwork& roads, const abilities::EffectRecordCatalog& records,
                                           double x, double y, double z, const RoadNetwork::LevelOf& level_of);

}  // namespace aoc::world
