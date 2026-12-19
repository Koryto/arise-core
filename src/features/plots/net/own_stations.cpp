#include "features/plots/net/own_stations.h"

namespace aoc::net {

void OwnStations::add(uint64_t spawn, double x_cm, double y_cm, uint64_t node, uint64_t plot) {
    if (spawn) spots_.add(spawn, x_cm, y_cm);
    if (node && plot) plots_.emplace(static_cast<int64_t>(node), static_cast<int64_t>(plot));
}

bool OwnStations::owns(const aoc::world::PlotActorSpawn& spawn) const {
    return plots_.count({spawn.node_plot.node, spawn.node_plot.plot}) != 0 ||
           spots_.stands(static_cast<uint64_t>(spawn.pop_instance_id), spawn.x, spawn.y);
}

}  // namespace aoc::net
