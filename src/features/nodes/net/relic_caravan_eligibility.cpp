#include "features/nodes/net/relic_caravan_eligibility.h"
#include "features/caravans/data/node_turn_in.h"
#include "features/caravans/net/caravan_turn_in.h"

#include <algorithm>
#include <cmath>

namespace aoc::net {

// CL439850 CanTurnInToCityNode protocol-ref: full XYZ distance at
// protocol-ref, strict < radius at protocol-ref,
// current stage >= minimum (+0x468), vehicle type in accepted types (+0x458).
// SDK FCityNodeRecordBase / the CacheDB-derived node_turn_in_table.inc supply
// the rule; centre and current level come from this map's live node catalog.
// Reusing these checks for relic arrival, the separate relic minimum level,
// and choosing the closest eligible node (record ID breaks ties) are server
// policy: docs/node-relic-wire.md, Caravan delivery. This does not return the
// vehicle to a stable or change the older manual TurnIn's 2D/slack rule.
std::optional<RelicCaravanDestination> find_relic_caravan_destination(
    std::span<const TurnInNode> nodes, const std::array<double, 3>& at,
    uint8_t vehicle_type, uint8_t minimum_relic_level) {
    if (vehicle_type != StabledVehicle::kCaravan) return std::nullopt;
    for (double coordinate : at)
        if (!std::isfinite(coordinate)) return std::nullopt;

    std::optional<RelicCaravanDestination> chosen;
    for (const auto& node : nodes) {
        const auto* rule = find_node_turn_in(node.record);
        // The caller must supply an actual exported row, not an enlarged
        // radius or a made-up node. Unknown live levels are not admission.
        if (!rule || !rule->takes_caravans || !node.takes_caravans ||
            !node.level || *node.level > 6 || *node.level < rule->minimum_level ||
            *node.level < minimum_relic_level ||
            !std::isfinite(node.radius_cm) || !(node.radius_cm > 0) ||
            node.radius_cm != rule->radius_cm || node.minimum_level != rule->minimum_level)
            continue;
        bool finite = true;
        for (double coordinate : node.centre) finite = finite && std::isfinite(coordinate);
        if (!finite) continue;
        const double distance = std::hypot(at[0] - node.centre[0], at[1] - node.centre[1], at[2] - node.centre[2]);
        if (!(distance < rule->radius_cm)) continue;
        if (!chosen || distance < chosen->distance_cm ||
            (distance == chosen->distance_cm && node.record < chosen->node))
            chosen = RelicCaravanDestination{node.record, *node.level, distance};
    }
    return chosen;
}

std::optional<RelicCaravanRefusal> explain_no_relic_destination(
    std::span<const TurnInNode> nodes, const std::array<double, 3>& at,
    uint8_t vehicle_type, uint8_t minimum_relic_level) {
    if (vehicle_type != StabledVehicle::kCaravan) return std::nullopt;
    if (find_relic_caravan_destination(nodes, at, vehicle_type, minimum_relic_level)) return std::nullopt;
    for (double coordinate : at)
        if (!std::isfinite(coordinate)) return std::nullopt;
    const TurnInNode* nearest = nullptr;
    const NodeTurnIn* nearest_rule = nullptr;
    double best = 0;
    for (const auto& node : nodes) {
        const auto* rule = find_node_turn_in(node.record);
        if (!rule || !(rule->radius_cm > 0)) continue;
        const double distance = std::hypot(at[0] - node.centre[0], at[1] - node.centre[1], at[2] - node.centre[2]);
        if (!(distance < rule->radius_cm)) continue;
        if (!nearest || distance < best) {
            nearest = &node;
            nearest_rule = rule;
            best = distance;
        }
    }
    if (!nearest) return std::nullopt;
    RelicCaravanRefusal out;
    out.node = nearest->record;
    out.needed = std::max<uint8_t>(nearest_rule->minimum_level, minimum_relic_level);
    if (!nearest_rule->takes_caravans || !nearest->takes_caravans) out.why = RelicCaravanRefusal::Why::NoCaravans;
    else if (!nearest->level) out.why = RelicCaravanRefusal::Why::LevelUnknown;
    else {
        out.why = RelicCaravanRefusal::Why::BelowLevel;
        out.level = *nearest->level;
    }
    return out;
}

}  // namespace aoc::net
