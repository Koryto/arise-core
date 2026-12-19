#pragma once
// The ICD a plot's crate vendor opens with: its Sell Crate, its store and -- when its greeting opens -- its dialogue input. The dressing every plot NPC gets
// (world/starter_npc_catalog.h dress_starter_npc) is the talk-only IC of its dialogue, with no Sell Crate and no store, so no crate was sold at the Market, Citizen,
// Settlement, Guild, Harbor, Smugglers or Starter vendor of a node (docs/trading.md "Selling at a node's commodity vendors"). plot_npc_placement
// (net/game_server/starter_npcs.inl) builds this ICD in its place for every NPC whose ICD is a crate vendor's, and world::vendor_interactable makes the IC of it;
// the 78 on its Sell Crate and its store reaches handle_commodity_vendor_interact (net/game_server/crate_sales.inl), the one on its dialogue the starter NPCs' own.
#include "features/commodity_crates/data/commodity_crate_catalog.h"
#include "world/starter_npc_catalog.h"
#include "world/vendor_catalog.h"

namespace aoc::commodity_crates {

/// The NPC's ICD `icd` (design/starter-npcs.json) as the crate vendor `vendor` (CommodityCrateCatalog::vendor_for_icd) uses it, in the ICD's order: the input at
/// `vendor.sell_zone` is Sell Crate, the one at `vendor.store_zone` the store, and with `dialogue` the one at `vendor.dialogue_zone` the dialogue (the Construction
/// Crate Vendor has no store and no dialogue). Any other input is left out. The id, the name, the radius and the tolerance are the ICD's. The inputs carry their PID
/// alone, as the dressing's did, but for the FailMessage the vendor's row names for the input (h14 leaf 25, `Vendor::sell_fail_message` for Sell Crate, `store_fail_message` for the store):
/// the Guild's two inputs and the Construction Crate Vendor's one, as retail sends them (design generator:92, docs/harbours.md:619-620); no icon (retail sends one beside each,
/// README Table 1).
aoc::world::VendorIcd crate_vendor_icd(const aoc::world::StarterNpcIcd& icd, const Vendor& vendor, bool dialogue);

}  // namespace aoc::commodity_crates
