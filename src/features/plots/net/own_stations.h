#pragma once
// The crafting and processing stations this server stands by itself at the starting places (GameServer::station_sites_,
// develop-sync D2: design/crafting-stations.json and trade-routes.json), and the rule a plot population's station is one
// of them by (docs/plot-actors.md, "Runtime"): it stands on a plot one of them names (node and plot), or it is one of
// their population instances within StandingSpots::kMatchCm (x and y) of that station.
//
// Not the instance alone: one record is placed at many nodes. The Bonfire and Hammerrest villages' Weaving station,
// 0x5429e679a1460004, is every Scientific node's Encampment Weaving station too, and matched by the instance alone none
// of the seven stood one (#1524; the Divine, Economic and Martial Encampment sets lost their Lumbermilling, Animal
// Husbandry, Farming, Metalworking and Weaponsmithing stations the same way). GameServer::starting_place_station_filter
// asks it of every crafting and processing spawn.
#include "features/plots/data/plot_population_catalog.h"
#include "world/standing_spots.h"

#include <cstdint>
#include <set>
#include <utility>

namespace aoc::net {

class OwnStations {
public:
    /// One station: its spawn record (0: none, as a crate station's), where it stands, and its node and plot (0: none).
    void add(uint64_t spawn, double x_cm, double y_cm, uint64_t node, uint64_t plot);
    /// Whether `spawn` is one of the stations added. Its kind is not asked: the caller asks only of stations.
    bool owns(const aoc::world::PlotActorSpawn& spawn) const;

private:
    std::set<std::pair<int64_t, int64_t>> plots_;  // (node, plot)
    aoc::world::StandingSpots spots_;
};

}  // namespace aoc::net
