// The Sportfishing Vendor a plot stands (design/starter-npcs.json: the two "Sportfishing Vendor" rows of "stands": "plot", ICD_Harbor_Sportfishing_Vendor,
// the ICD of the harbour's vendor too): what its two inputs do there, read from the harbour catalog (its "Fishing Crate Vendor" input, zone 0) and the VendorCatalog
// (its lure store, zone 1).
//
// Retail's ICD has no Talk input: the Cookhouse greeting its population row names (zLegacy_ServiceBuildingNPC_Cookhouse) is legacy data and is no permission to offer one
// (design generator, docs/harbours.md). The lure store's VendorDef is not on the ICD's input: it is the VendorDef of the vendor rows that stand with this ICD
// (design/harbours.json vendor_catalog, Harbor_Sportfishing_Lures), so the plot vendor's store is found from those rows.
#pragma once

#include "world/harbour_catalog.h"
#include "world/vendor_catalog.h"

#include <cstdint>
#include <optional>

namespace aoc::world {

struct PlotSportfishingVendor {
    uint16_t sale_zone = 0;                       // "Fishing Crate Vendor": a fish crate on the back, the sport lane's sale window
    std::optional<uint16_t> store_zone;           // "Open Vendor": the lure store, when the VendorCatalog has it (the harbours' vendor_catalog merged)
    uint64_t store_vendor_def = 0;                // the store it opens
};

/// What `icd`, a harbour catalog ICD, does at a plot, when it is the Sportfishing Vendor's: a sport-fish sale input (needing nothing from the VendorCatalog, so the sale
/// stands even when the store's data did not merge) and, when the VendorCatalog lists an Open Vendor input of this ICD whose VendorDef the vendor rows agree on (and stock) and the
/// harbour ICD has that input too, the lure store. Nothing for an ICD with no sale input; no store is guessed from rows that disagree.
inline std::optional<PlotSportfishingVendor> plot_sportfishing_vendor(const VendorCatalog& vendors, const HarbourIcd& icd) {
    const HarbourInput* sale = nullptr;
    for (const auto& input : icd.inputs)
        if (input.action == HarbourInputAction::SportfishCrateSale) sale = &input;
    if (!sale) return std::nullopt;
    PlotSportfishingVendor out{sale->zone, std::nullopt, 0};
    const auto* listed = vendors.icd(icd.id);
    if (!listed) return out;
    const VendorInput* store = nullptr;
    for (const auto& input : listed->inputs)
        if (input.action == VendorAction::OpenVendor) store = &input;
    const auto* harbour_store = store ? icd.input(store->zone) : nullptr;
    if (!harbour_store || harbour_store->action != HarbourInputAction::OpenVendor) return out;
    uint64_t vendor_def = store->vendor_def;
    if (!vendor_def) {
        for (const auto& row : vendors.vendors()) {
            if (row.icd != icd.id) continue;
            if (!row.vendor_def || (vendor_def && vendor_def != row.vendor_def)) return out;
            vendor_def = row.vendor_def;
        }
    }
    if (!vendor_def || !vendors.vendor_def(vendor_def)) return out;
    out.store_zone = store->zone;
    out.store_vendor_def = vendor_def;
    return out;
}

}  // namespace aoc::world
