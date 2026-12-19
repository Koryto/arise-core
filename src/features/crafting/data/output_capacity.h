#pragma once
// Deterministic station output envelope, shared by the legacy and plot station paths.
#include "features/crafting/data/recipe_distribution.h"
#include "items/equipment_service.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aoc::world {

// How a claim puts one roll into the bags: the two flags of items::EquipmentService::CraftOutput that choose the stack it joins.
// The capacity query has to place a roll as the claim will, or it refuses what the claim would have made (docs/crafting.md
// section 13: "Each ingress must use its actual existing claim placement behavior"). One constant a claim, named by the claim
// and by the preflight in front of it.
struct ClaimPlacement {
    bool top_up=false;        // CraftOutput::top_up: onto a compatible stack held first (EquipmentService::tops_up)
    bool equal_stacks=false;  // CraftOutput::equal_stacks: a resource by same_stack alone, as grant_up_to places it
};
// A world station's processing claim, GameServer::claim_processing_job: every roll, a resource too, tops up a compatible stack held.
inline constexpr ClaimPlacement kWorldProcessingClaim{true,false};
// A plot station's, ProcessingJobs::claim: the same, and a resource joins an equal stack by same_stack alone.
inline constexpr ClaimPlacement kPlotProcessingClaim{true,true};

// One line of a claim, placed as `placement` says.
items::EquipmentService::CraftOutput claim_output(uint64_t item,uint32_t quantity,std::optional<uint32_t> quality,
                                                  ClaimPlacement placement);

// One planned output of a profession station's fast craft, as GameServer::settle_fast_craft makes it and
// preflight_profession_craft asks whether it fits: both build it here, so the preflight cannot be stricter than the craft.
// A crate goes onto the back or nowhere (CargoHold, equip_only) and never joins a stack (its CrateGuid); anything else tops up
// an equal stack held first (docs/inventory-domain.md "Grants top up an equal stack"), a tool onto `tool_slot` when it has one.
items::EquipmentService::CraftOutput fast_craft_output(uint64_t item,uint32_t quantity,std::optional<uint32_t> quality,
                                                       bool crate,std::optional<items::EquipSlot> tool_slot);

// `main` is the EXISTING normalized plan's TOTAL outputs, including its quality/equipment/top-up
// policy, not recipe quantities to be evaluated or multiplied again. Only distribution counts
// are per unit. `byproduct_quality` is the plan's existing base/output_quality (nullopt: creation
// default). Project policy: sum duplicate items WITHIN each reachable entry, then take each
// item's maximum across positive-weight entries, times units. ALL those maxima are included,
// even when mutually exclusive. This conservative envelope intentionally is not a possible roll.
// No distribution, an empty table, an empty entry and a zero-total table can all make nothing.
// The roll/weights are untouched. Invalid input, checked overflow, or a claim count above
// UINT32_MAX throws invalid_argument. Work is bounded by 4096 table entries/item rows and
// EquipmentService::kMaxCapacityOutputs; no per-unit loop or tentative stack list is built.
// `byproduct_placement` is the claim's own for the by-product lines this adds (the main lines carry their flags already).
std::vector<items::EquipmentService::CraftOutput> bound_craft_outputs(
    std::span<const items::EquipmentService::CraftOutput> main,const RecipeDistribution* distribution,
    uint64_t units,std::optional<uint32_t> byproduct_quality=std::nullopt,ClaimPlacement byproduct_placement={});

// The complete planning query: arithmetic/definition/creation/room failures become a refusal,
// not a material take or a job. No reservations; `takes` (the plan's own, which the craft or the
// queue takes in the same step it stores) come off a copy of `before` first, so the room they free counts.
// Call BEFORE spending, taking materials, rolling rewards or creating a job. Callers adapt
// CraftResult/CraftPlan's normalized outputs to CraftOutput; they must not call craft_items here.
std::optional<std::string> craft_output_capacity_refusal(const items::EquipmentService& equipment,
    const items::InventorySnapshot& before,const std::string& class_name,
    std::span<const items::EquipmentService::CraftOutput> main,const RecipeDistribution* distribution,
    uint64_t units,std::optional<uint32_t> byproduct_quality=std::nullopt,ClaimPlacement byproduct_placement={},
    const std::vector<items::InventorySession::Take>& takes={});

} // namespace aoc::world
