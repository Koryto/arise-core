#pragma once
// The boats' share of the node table's VehicleDeployRadius as config/boats.json
// sets it (docs/boats.md 4.2, "The node table's deploy radius"): each of
// design/boats.json's harbours at `harbour_deploy_radius_cm`. The settlements'
// rule (40000 cm from level 3) is the caravans' constant, which the node table
// carries whether the boats are on or not (features/caravans/data/
// node_deploy_radii.h); GameServer lays the harbours on top of it
// (caravans.inl `node_table_deploy_radii`), and test_node_table_codec does the
// same. Header only -- VehicleDeployRadii is.
#include "features/nodes/net/node_levels.h"
#include "world/boats/boat_catalog.h"
#include "world/boats/boat_settings.h"

#include <cstdint>

namespace aoc::world::boats {

inline aoc::net::world_state::VehicleDeployRadii node_deploy_radii(const BoatCatalog& catalog,
                                                                   const BoatSettings& settings) {
    aoc::net::world_state::VehicleDeployRadii radii;
    if (!settings.enabled || !settings.node_deploy_radius) return radii;
    for (const auto& harbor : catalog.harbors())
        radii.nodes[static_cast<int64_t>(harbor.node_id)] = static_cast<float>(settings.harbour_deploy_radius_cm);
    return radii;
}

}  // namespace aoc::world::boats
