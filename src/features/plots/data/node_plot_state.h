#pragma once
// One plot's own persisted state: what a mayor's purchase-building,
// purchase-expansion or demolition action changes, kept across a restart
// (features/plots/storage/node_plot_store.h) and read back into a node's item list
// and PlotOverview (features/plots/net/node_plots.h,
// protocol notes, "Plot model"). The subset of
// `FAoCNodePlotState` (client type layout, the live
// server-side struct -- not the wire DTO `FAoCNodeSummaryPlot` at :22378) this
// server actually tracks: contributions (crate progress) but no votes.
#include <cstdint>
#include <vector>

namespace aoc::world {

// One resource's progress: `item` is the crate item itself, `quantity` the crates contributed so far
// (protocol notes, "Construction contributions"; deliver_mining f800 Progress).
struct PlotContribution {
    int64_t item = 0;
    int32_t quantity = 0;
};

struct NodePlotState {
    int64_t building = 0;  // client type layout, BuildingId
    // EBuildingState, 0..7 (structs.hpp:627-638; :40129, State).
    uint8_t state = 0;
    int64_t building_phase_end = 0;  // structs.hpp:40123, BuildingPhaseEndTime
    // Skill-tree rank ids bought for this plot's expansion tree, oldest
    // first, never trimmed (structs.hpp:40101, PurchasedExpansions).
    std::vector<int64_t> purchased;
    // EAoCExpansionState, 0..10 (structs.hpp:609-623; :40126, ExpansionProjectState).
    uint8_t expansion_state = 0;
    int64_t expansion = 0;            // structs.hpp:40121, InProgressExpansionId
    int64_t expansion_phase_end = 0;  // structs.hpp:40125, ExpansionPhaseEndTime
    // Crate progress while UnderConstruction (building) / xstate 4 (expansion), in the order the
    // resources were first contributed (deliver_mining f1545, metal f24691: the 216 lists them so).
    std::vector<PlotContribution> building_contribution;
    std::vector<PlotContribution> expansion_contribution;
};

// The named subset of EBuildingState (client type layout)
// `state`/`NodePlotState::state` is ever compared against or set to outside
// a design-record-driven value; the rest of 0..7 stays a bare number on the
// wire, with no local name needed. `kMax` is the same bound
// `NodePlotStore::save` and `!plot`'s own building form already check
// against (EBuildingState_MAX 8, so 0..7).
namespace building_state {
inline constexpr uint8_t kUnderConstruction = 1;
inline constexpr uint8_t kOperational = 2;
inline constexpr uint8_t kDemolition = 7;
inline constexpr uint8_t kMax = 7;
}  // namespace building_state

// The named subset of EAoCExpansionState (client type layout:
// 609-623) `expansion_state` is ever compared against or set to. `kMax` is
// the bound `NodePlotStore::save` and `!plot`'s own exp form check against
// (EAoCExpansionState_MAX 11, so 0..10).
namespace expansion_state {
inline constexpr uint8_t kPlayerContribution = 4;
inline constexpr uint8_t kPostPlayerContribution = 5;  // client type layout
inline constexpr uint8_t kConstruction = 6;             // client type layout
inline constexpr uint8_t kFinished = 10;
inline constexpr uint8_t kMax = 10;
}  // namespace expansion_state

}  // namespace aoc::world
