#pragma once
// The settlement player marketplace's NPC (docs/marketplace.md "The Marketplace Manager"): who he is in the retail data, and
// the InteractableComponent's ICD he opens with.
//
// SEEN in the client's CacheDB (scratchpad research data/scan_market.txt; design/starter-npcs.json:21980-22004):
//   * population instance t230 Node_Vendor_Gear_marketplace 0x5429e7600dba0000, display name "Marketplace Manager",
//     ESnappingRules::ExactLocation, on the Marketplace plot of every Village (L3) and Town (L4) (design/plot-populations.json
//     ServiceBuilding_L3/L4_Marketplace_Operational_Vendors, key 3); the City and Metropolis sets are empty in this client
//     (design/plot-populations.json:3782, :3869) -- lend_manager stands him there, a server choice (below);
//   * ICD t155 ICD_ID_MarketplaceVendor 0x5429e874ee5103ad, InteractRadius 200, tolerance 100, one input InteractInput1 (zone
//     0), PublicInteraction, no icon;
//   * that input's PID t223 ID_MarketplaceVendor 0x5429e7600de50001, whose one action response t10 AR_MarketplaceVendor
//     0x5429e7600e070002 is EActionResponse::OpenMarketplaceWindow (25, client type layout) with no VendorId:
//     he is not a store, and no other record in the CacheDB opens the player market.
//
// Retail's IC on him (12 captured opens, design generator:63, 80, 113, 138, 146, 253, 262,
// 273, 331, 353, 627, 820): h5 the ICD, h14 [0] ID_MarketplaceVendor with no icon leaves, h15 Public x4 -- what
// world::vendor_interactable writes for this one-input, no-icon ICD. Before the marketplace this server gave him no IC at all
// (plot_npc_placement had no branch for an input that opens a window it does not know), so the client showed no F.
#include "world/starter_npc_catalog.h"
#include "world/vendor_catalog.h"

#include <cstdint>
#include <optional>

namespace aoc::world {
class PlotPopulationCatalog;
}

namespace aoc::marketplace {

/// ID_MarketplaceVendor: the PlayerInteractionDef of the Manager's one ICD input (OpenMarketplaceWindow).
inline constexpr uint64_t kMarketplaceWindowPid = 0x5429e7600de50001ULL;
/// ICD_ID_MarketplaceVendor.
inline constexpr uint64_t kMarketplaceManagerIcd = 0x5429e874ee5103adULL;
/// Node_Vendor_Gear_marketplace, the population instance PlotActors stands.
inline constexpr uint64_t kMarketplaceManagerSpawn = 0x5429e7600dba0000ULL;

/// The ICD of a plot NPC whose ICD has the marketplace window's input, as world::vendor_interactable takes it: the starter-npcs
/// row's id, name, radius and tolerance, and every input with VendorAction::Unknown -- the Requisition Agent's shape, an input
/// that opens a window rather than a store or a dialogue. nullopt for every other ICD.
std::optional<aoc::world::VendorIcd> marketplace_manager_icd(const aoc::world::StarterNpcIcd& icd);

// SERVER CHOICE, NO SOURCE (docs/marketplace.md "DECIDED: the Manager at City and Metropolis", item 1): retail's client data stands no
// Manager above Town -- the Marketplace building's City and Metropolis level spawns name two empty sets
// (design/plot-populations.json:1549-1554, :3782, :3869) -- and what retail does there is not in our sources. The user decided,
// 2026-11-11, "Yes, stand him there (Recommended)" and "His Town spot alone (Recommended)": he stands at City and Metropolis at his
// Town spot, and nothing else of the Town set does.
/// The Town vendor set, ServiceBuilding_L4_Marketplace_Operational_Vendors (design/plot-population-gates.json:654-657): where the
/// Manager's Town spot is (design/plot-populations.json:3406).
inline constexpr int64_t kTownVendorSet = 0x5429e51976d6397aLL;
/// His entry in that set: key 3, population instance kMarketplaceManagerSpawn (design/plot-populations.json:3422-3424).
inline constexpr int64_t kManagerEntryKey = 3;
/// The Marketplace's City level-spawn set, empty in the client data (design/plot-populations.json:1549-1551, :3782).
inline constexpr int64_t kCityMarketSet = 0x5429e51976d639f6LL;
/// The Marketplace's Metropolis level-spawn set, empty in the client data (design/plot-populations.json:1552-1554, :3869).
inline constexpr int64_t kMetropolisMarketSet = 0x5429e51976d63a47LL;

/// Stands the Manager at City and Metropolis: lends his Town entry (kManagerEntryKey of kTownVendorSet) to the two empty sets,
/// so the Marketplace plot's spawns there are him alone, at his Town spot composed with that level's plot transform. True when
/// both sets got him; a set the catalog lacks or that is not empty is refused by PlotPopulationCatalog::lend_entry, which says
/// so, and an empty catalog (no design file) refuses both.
bool lend_manager(aoc::world::PlotPopulationCatalog& catalog);

}  // namespace aoc::marketplace
