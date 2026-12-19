#pragma once
// ============================================================================
//  features/caravans/data/node_turn_in.h
//
//  Which nodes take a caravan back into the stable, how far from the node, and from which level (docs/caravans-turn-in.md section B; docs/caravans.md M7.6).
//
//  WHERE IT COMES FROM. The vehicle bar's Vehicle_TurnIn is gated by the client's own `VehicleMayTurnIn(GetOwner())` (design/ability-definitions.json:35480; protocol-analyzed
//  2026-10-04: docs/caravans-turn-in.md B.2), and the node RECORD carries three fields it reads (FCityNodeRecordBase, client type layout):
//  LIVESTREAM_CaravanTurnInRadius, VehicleTypesAccepted and MinimumLevelToTurnInCaravan. design/city-nodes.json has none of them, so design generator
//  reads them out of the client's CacheDB.dbc (table 57) and writes node_turn_in_table.inc, which node_turn_in.cpp includes: ONE row per record of
//  design/city-nodes.json (81), keyed by the record's guid -- the number a vehicle's `stabled_node` and an OwnerInfo name -- with the name of design/city-nodes.json.
//  What the table says, in counts (test_node_turn_in pins them): 39 settlements take caravans at 35000 cm from level 3 (Village); Lionhold and SamiasHope take them at 6000
//  from level 3; the harbours and the artisan outposts take them from level 0 (Wilderness), at 30000, 35000 or 40000; and the test nodes take none.
//
//  A NODE THIS TABLE DOES NOT HOLD, or one the server's own catalog does not, accepts nothing: `find_node_turn_in` says none and the component refuses.
//
//  The radius is in CENTIMETRES, the unit of the node's own placement (CityNodeRecord::location) and of the node table's VehicleDeployRadius (40000 at a settlement): the reading the
//  one captured turn-in supports -- the wagon was turned in at Winstead 259 m from the node's placement, 350 m being its radius -- and not something a field's name proves.
// ============================================================================
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace aoc::net {

struct NodeTurnIn {
    /// The CityNodeRecord's guid (design/city-nodes.json "guid"): a vehicle's `stabled_node`.
    uint64_t record = 0;
    /// design/city-nodes.json's `name`, for the log.
    const char* name = "";
    /// LIVESTREAM_CaravanTurnInRadius, centimetres.
    float radius_cm = 0;
    /// VehicleTypesAccepted holds EAoCStabledVehicleType::Caravan / Boat (the boats lane's turn-in is not this table's to answer, but it is the same field).
    bool takes_caravans = false;
    /// The field's other half, kept so that a row is the whole of the design's field and test_node_turn_in can hold the generated table against design/city-nodes.json whole: no production code reads it
    /// (the boats' turn-in is the boats lane's).
    bool takes_boats = false;
    /// MinimumLevelToTurnInCaravan, an ENodeLevel (0 Wilderness, 1 Crossroads, 2 Encampment, 3 Village, 4 Town, 5 City, 6 Metropolis): the node must be at least this level NOW.
    uint8_t minimum_level = 0;
};

/// Loads the turn-in rows from a design/city-nodes.json file (called automatically on first access if not called explicitly).
void load_node_turn_in(const std::filesystem::path& city_nodes_path);

/// Every row, in the order design/city-nodes.json holds the records: the table's iteration seam, which only test_node_turn_in walks (production asks `find_node_turn_in` for one record).
const NodeTurnIn* node_turn_in_begin();
size_t node_turn_in_count();

/// The row of the node record `record`; nothing when the table holds none.
const NodeTurnIn* find_node_turn_in(uint64_t record);

}  // namespace aoc::net
