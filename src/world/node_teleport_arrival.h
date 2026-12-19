#pragma once
// Where a GM "city/node" travel (`player.teleport` with `node`) puts a player:
//
//  - Every settlement, harbour and outpost that owns an Emberspring within
//    `kNodeShrineRadiusCm` (41 of Verra_World_Master's 46 nodes, all <= 205 m,
//    plus Mt. Dun's Divine Gate) lands at that Emberspring's grounded arrival,
//    rather than `(0, 0)` of the node layout -- which sits inside the Stage 3-6
//    Town Hall / Citadel building in node towns, over a mountain shell above
//    Hammerrest's cavern, on a bench at Bonfire, or at `(0, 0, 0)` for Mt. Dun.
//  - The three shrineless harbours (`Layout_Harbor_A`, `details_level(0)`)
//    have `node.location` under their streamed wooden pier; their arrival sits
//    `EmberspringSet::kArrivalAboveCm` over the pier deck (`+112 cm`, where
//    `TUR_Harbor_Eastern` stands at `(0, 0)` of `Layout_Harbor_A`), held in
//    `MOVE_None` until `NodeLayoutReplicators::world_load_settled` finishes.
//  - Zone records with no world position (`Verra_Lawless_Ocean`, `[0, 0, 0]`)
//    return `std::nullopt` so the caller refuses rather than dropping into void.
#include "world/city_node_catalog.h"
#include "world/emberspring_ground.h"
#include "world/embersprings.h"

#include <array>
#include <cmath>
#include <optional>
#include <string>

namespace aoc::world {

inline constexpr double kNodeShrineRadiusCm = 25000.0;
inline constexpr double kHarbourDeckAboveOriginCm = 112.0;

struct NodeTeleportArrival {
    std::array<double, 3> at{};
    std::string where;
    const Emberspring* shrine = nullptr;
    ArrivalGround ground;
};

inline bool node_has_world_location(const CityNodeRecord& node) {
    return !(node.location[0] == 0.0 && node.location[1] == 0.0 && node.location[2] == 0.0);
}

inline const Emberspring* find_node_emberspring(const CityNodeRecord& node, const EmberspringSet& shrines) {
    if (node.name == "Verra_ANV_StartingArea_DivineGate") {
        for (const auto& s : shrines.shrines)
            if (s.name == "ANV_Dunzenkell_Divine_Gate") return &s;
        return nullptr;
    }
    if (!node_has_world_location(node)) return nullptr;
    const Emberspring* best = nullptr;
    double best_d = kNodeShrineRadiusCm;
    for (const auto& s : shrines.shrines) {
        const double d = std::hypot(s.x_cm - node.location[0], s.y_cm - node.location[1]);
        if (d <= best_d) {
            best_d = d;
            best = &s;
        }
    }
    return best;
}

inline std::optional<NodeTeleportArrival> node_teleport_arrival(const CityNodeRecord& node,
                                                                const EmberspringSet& shrines,
                                                                const WorldGround* ground,
                                                                const NodePlatforms* platforms,
                                                                double search_cm = kSpawnSearchCm) {
    NodeTeleportArrival out;
    if (const auto* shrine = find_node_emberspring(node, shrines)) {
        out.shrine = shrine;
        const auto raw = EmberspringSet::arrival(*shrine);
        if (ground) {
            const bool keep = platforms && platforms->keeps(*ground, raw[0], raw[1], shrine->z_cm);
            out.ground = grounded_arrival(*ground, raw, shrine->z_cm, EmberspringSet::kArrivalAboveCm, search_cm, keep);
            out.at = out.ground.at;
        } else {
            out.at = raw;
            out.ground.at = raw;
            out.ground.floor_z = shrine->z_cm;
        }
        out.where = node.label() == shrine->display_name
                        ? "the " + shrine->display_name + " Emberspring"
                        : node.label() + " (the " + shrine->display_name + " Emberspring)";
        return out;
    }
    if (!node_has_world_location(node)) return std::nullopt;
    const auto& c = node.location;
    const bool harbour = node.details_level(0);
    const double anchor_z = c[2] + (harbour ? kHarbourDeckAboveOriginCm : 0.0);
    const std::array<double, 3> raw{c[0], c[1], anchor_z + EmberspringSet::kArrivalAboveCm};
    if (ground) {
        const bool keep = platforms && platforms->keeps(*ground, raw[0], raw[1], anchor_z);
        out.ground = grounded_arrival(*ground, raw, anchor_z, EmberspringSet::kArrivalAboveCm, search_cm, keep);
        out.at = out.ground.at;
    } else {
        out.at = raw;
        out.ground.at = raw;
        out.ground.floor_z = anchor_z;
    }
    out.where = node.label() + (harbour ? "'s pier" : "'s centre");
    return out;
}

}  // namespace aoc::world
