#pragma once
// The points of a multi-step go-to commission (docs/crafting.md 2.4, "The five SAN go-tos of several steps"), and the map circles every
// commission row writes: the five SAN go-tos of several points (zLegacy_Com_SAN_Goto_*_Path, _TwoTotems) are N GoTo
// objectives and a Custom last, which completes when `<quest>.<custom>.NumObjectiveCompletions` reaches N
// (design generator, "steps"). design generator digests the five
// into "GoToSteps" rows of design/commissions.json and refuses any other shape; this file reads a row's "steps". Pure data:
// which points a holder has reached is CommissionInstance::steps_done (world/commission_state.h), and what standing in an
// area does is a later step's.
//
// A go-to point is a CommissionGoToPoint. It is not a CommissionStep (world/commission_state.h): that is the second
// objective of a two-objective commission, the TurnIn after a fishing Collect, and a GoToSteps row has none.
#include "world/goto_arrival.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// One map marker of an accepted commission's objective, as retail's server
/// works it out (docs/crafting.md C5c): a RadiusArea (1) is the circle the
/// world map draws, a SpecificLocations (0) a lone creature's point.
/// make_commissions.py clusters the objective's creatures' spawn points
/// with the objective's own FQuestClusteringParameters (the exe's clustering,
/// design generator).
struct CommissionMarker {
    /// EMarkerDisplayType (client type layout, the type of an
    /// FObjectiveIndicatorCluster's DisplayType, :15562-15575): 0 SpecificLocations (a point), 1 RadiusArea (a
    /// circle), 2 Hidden, 3 EMarkerDisplayType_MAX (the enum's end marker, not a type: from_json refuses it). Two
    /// bits on the wire.
    uint8_t display = 1;
    std::array<double, 3> center{};    // cm; the wire rounds it (QuestCodec::quantize)
    float radius = 0;                  // cm
    uint32_t points = 0;               // the spawn points it covers
};

/// Most points a multi-step go-to has: CommissionInstance::steps_done is one bit for each. The five rows have 2 to 5.
inline constexpr uint32_t kMaxCommissionSteps = 32;

/// A row's [x, y, z] in cm, three numbers or a std::runtime_error.
std::array<double, 3> commission_position(const nlohmann::json& value);

/// One FObjectiveIndicatorCluster of a commission's row, as "markers" (the circles the map draws), "goto" (the areas a GoTo is done in)
/// and a step's both list it: a display type (0, 1 or 2), a center and a radius in cm, and the spawn points it covers if it says.
/// `whose` names which of them it is in a refusal ("a marker's", "a go-to area's"). A std::runtime_error names `commission` and `whose`.
CommissionMarker commission_marker_from_json(const nlohmann::json& entry, const std::string& commission,
                                             const std::string& whose);

/// One GoTo point of a multi-step go-to: its own t366 objective, the area standing in decides it (as a single go-to's `goto_areas`),
/// the circles the map draws for it, and which points it wakes.
struct CommissionGoToPoint {
    uint64_t objective = 0;           // t366 (the extract's "steps"[].objectives[], a GoTo)
    std::string objective_name;
    /// Awake and visible once accepted (the objective's bStartsActive and not bStartsHidden); the others start asleep and
    /// hidden and are woken by the OnSuccess of another point (`unlocks`).
    bool starts = false;
    /// Indices of the later points its success reveals and wakes (RevealObjective and ActivateObjective in its OnSuccess).
    std::vector<uint32_t> unlocks;
    std::vector<GoToArea> goto_areas;
    std::vector<CommissionMarker> markers;
    /// An Interact point (the five SAN Investigate commissions) names the actor def (t225 InteractableActorDef) whose use reaches
    /// it, instead of an area: 0 for a GoTo point. A point has exactly one of `goto_areas` and `interact`.
    uint64_t interact = 0;
    /// Awake yet not shown until its own success reveals it (the objective's bDefaultAwake and bDefaultHidden). Only an Interact
    /// point can be (it must start awake); a GoTo point awake is visible.
    bool hidden = false;
};

/// A multi-step row's "steps": 2 to kMaxCommissionSteps of them, in the order the quest lists its GoTo or Interact objectives. A
/// std::runtime_error names `commission` for a point with both or neither of an area ("goto") and an actor def ("interact"), a GoTo
/// point with no circle (an Interact point may have none), a point that is hidden and is not an Interact point that starts awake, an
/// objective listed twice, an `unlocks` that is not a later point or names one twice, none that starts, or a point that starts asleep
/// and is woken by none or by two.
std::vector<CommissionGoToPoint> commission_steps_from_json(const nlohmann::json& steps, const std::string& commission);

/// Whether point `step` is reached: bit `step` of `steps_done` (CommissionInstance::steps_done). A point past kMaxCommissionSteps is not.
bool commission_step_reached(uint32_t steps_done, uint32_t step);

/// Whether point `step` is awake: it starts so, or the success of a reached point wakes it (its `unlocks`, the RevealObjective and
/// ActivateObjective of that point's OnSuccess). A reached point stays awake. False for a point that is not in `steps`.
bool commission_step_awake(const std::vector<CommissionGoToPoint>& steps, uint32_t steps_done, uint32_t step);

/// Whether point `step` can be reached now: awake and not yet reached. These are the points the map draws a circle for and the
/// arrival of the holder counts.
bool commission_step_active(const std::vector<CommissionGoToPoint>& steps, uint32_t steps_done, uint32_t step);

}  // namespace aoc::world
