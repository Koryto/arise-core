#pragma once
// ============================================================================
//  features/caravans/data/node_deploy_radii.h
//
//  The node table's VehicleDeployRadius for the caravans (docs/caravans.md M7.4 slice 0; docs/caravans-master.md E "Slice 0", A.5 and D.3).
//
//  WHY. Every item of the node table -- the GameState's idx 26, FClientNodeData -- ends with the node's VehicleDeployRadius, which the client's
//  AAoCPlayerController::IsInNodeDeployRadius checks a vehicle's placement against ("Too far from deploy radius!"; the function's name is a string in
//  protocol notes and its body is not dumped, so what it compares is the boats lane's reading of its live log, docs/boats.md 4.2,
//  not a finding of ours). Develop sent 0 for every node (node_table_codec.cpp writes the field, nothing set it), and a radius of 0 refuses every placement.
//
//  THE RULE, from the captures: 40000 cm at every node of level 3 or 4 -- Village and Town --, 20000 at the ten harbours (level 0) and 0 everywhere else
//  (levels 1 and 2, the starting areas, the artisan outposts, the open ocean). Two retail tables say so, 46 nodes each and read to the last bit: the replay's
//  GameState open (fixtures/reference trace, held by test_node_table_codec's replay_nodes()) and the tank caravan session's pkt8860
//  (src/protocol/tools/reference wire vector, held by test_trade_node_table). Winstead, Dhurgrum and Kal Torhum are 40000. Retail's own
//  source is FNodeModificationRecordBase.VehicleDeployRadius, which this repository has no export of, so the numbers are the captured ones. NO captured node is
//  of level 5 or 6 (no table has one), so "level 3 or above" is a guess past Town: the rule says 40000 there too, and a node raised with `!nodelevel` to City or
//  Metropolis is where a live round would show it wrong.
//
//  WHAT THIS SETS AND WHAT IT LEAVES. It sets the rule by level: `VehicleDeployRadii::from_level` and `level_radius`. It leaves `nodes` EMPTY: the ten harbours' 20000
//  is the boats lane's (a node list from its design/boats.json, `harbour_deploy_radius_cm`), and with it empty a harbour at level 0 carries 0 here. The struct is the
//  boats lane's own (features/nodes/net/node_levels.h, `VehicleDeployRadii`, the same names and the same semantics as on origin/fishing-and-harbours), so that when
//  that branch merges there is ONE `INodeLevelSink::vehicle_deploy_radii()`: its harbours in `nodes`, and these two numbers -- which must not depend on the boats being
//  enabled -- for every settlement.
//
//  THE NUMBERS carry the names the boats lane's config/boats.json gave them (`settlement_deploy_radius_level`, `settlement_deploy_radius_cm`; the boats lane dropped those two
//  keys when its review found them read by nothing), as constants and not as a config file: they are captured facts and not tunables, and a second reader of a file their
//  branch already reads would be a second implementation of one thing. The day a caravans file exists, it replaces the two constants.
// ============================================================================
#include "features/nodes/net/node_levels.h"

#include <cstdint>

namespace aoc::net {

/// The node level from which a node carries `kSettlementDeployRadiusCm` (`settlement_deploy_radius_level`): 3, Village (every captured node of level 3 or 4 does; none is above).
inline constexpr uint8_t kSettlementDeployRadiusLevel = 3;
/// The radius a settlement carries, in centimetres (`settlement_deploy_radius_cm`): 40000, as every captured node of level 3 or 4 does (a ring of 400 m).
inline constexpr float kSettlementDeployRadiusCm = 40000.0f;

/// The caravans' share of the node table's VehicleDeployRadius: every node at `kSettlementDeployRadiusLevel` or above carries `kSettlementDeployRadiusCm`, no
/// node has a radius of its own (the harbours' are the boats lane's), every other node 0.
inline aoc::net::world_state::VehicleDeployRadii caravan_node_deploy_radii() {
    aoc::net::world_state::VehicleDeployRadii radii;
    radii.from_level = kSettlementDeployRadiusLevel;
    radii.level_radius = kSettlementDeployRadiusCm;
    return radii;
}

}  // namespace aoc::net
