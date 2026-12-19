#include "world/baghorn_husbandry_gate.h"

#include <algorithm>

namespace aoc::world {

namespace {

bool is_baghorn_listing(const VendorDef& vd, const VendorInventory& inventory, const VendorListing& listing) {
    return vd.id == BaghornHusbandryGate::kFarmingVendorDef &&
           inventory.id == BaghornHusbandryGate::kFarmingVendorT3Inventory &&
           listing.item == BaghornHusbandryGate::kTrainableAlpineBaghorn;
}

const VendorInventory* find_farming_t3(const VendorDef& vd) {
    if (vd.id != BaghornHusbandryGate::kFarmingVendorDef) return nullptr;
    for (const auto& inv : vd.inventories)
        if (inv.id == BaghornHusbandryGate::kFarmingVendorT3Inventory) return &inv;
    return nullptr;
}

}  // namespace

std::vector<VendorUnavailableList> BaghornHusbandryGate::vendor_unavailable(const VendorDef& vd,
                                                                            const VendorPlace& place, bool enabled) {
    auto lists = VendorCatalog::unavailable(vd, place);
    if (!enabled) return lists;
    const auto* t3 = find_farming_t3(vd);
    if (!t3) return lists;

    const VendorListing* baghorn = nullptr;
    for (const auto& listing : t3->listings)
        if (listing.item == kTrainableAlpineBaghorn) {
            baghorn = &listing;
            break;
        }
    if (!baghorn) return lists;

    const bool has_farming = place.expansions.contains(kMasterFarmingExpansion);
    const bool has_husbandry = place.expansions.contains(kMasterAnimalHusbandryExpansion);

    // Both built -> full T3 tab open; neither built -> whole T3 tab locked as in retail.
    if (has_farming == has_husbandry) return lists;

    const auto find_t3_entry = [&]() {
        return std::find_if(lists.begin(), lists.end(),
                            [&](const VendorUnavailableList& entry) { return entry.inventory.index == t3->index; });
    };

    if (has_farming && !has_husbandry) {
        // Master Farming is built, Master Animal Husbandry is not: hide only the Baghorn listing.
        auto it = find_t3_entry();
        if (it == lists.end()) {
            VendorUnavailableList added;
            added.inventory = {t3->index, {}, false};
            added.listings.push_back({baghorn->index, {}, true});
            const auto pos = std::find_if(lists.begin(), lists.end(), [&](const VendorUnavailableList& entry) {
                return entry.inventory.index > t3->index;
            });
            lists.insert(pos, std::move(added));
        } else {
            const auto lit = std::find_if(it->listings.begin(), it->listings.end(),
                                          [&](const VendorUnavailable& u) { return u.index == baghorn->index; });
            if (lit == it->listings.end()) {
                const auto lpos = std::find_if(it->listings.begin(), it->listings.end(),
                                               [&](const VendorUnavailable& u) { return u.index > baghorn->index; });
                it->listings.insert(lpos, {baghorn->index, {}, true});
            } else {
                lit->predicate_failures.clear();
                lit->hidden = true;
            }
        }
        return lists;
    }

    // !has_farming && has_husbandry: open Farming_Vendor_T3 with every non-Baghorn listing hidden.
    VendorUnavailableList opened;
    opened.inventory = {t3->index, {}, false};
    for (const auto& listing : t3->listings) {
        if (listing.item == kTrainableAlpineBaghorn) continue;
        opened.listings.push_back({listing.index, {}, true});
    }
    if (auto it = find_t3_entry(); it != lists.end()) {
        *it = std::move(opened);
    } else {
        const auto pos = std::find_if(lists.begin(), lists.end(), [&](const VendorUnavailableList& entry) {
            return entry.inventory.index > t3->index;
        });
        lists.insert(pos, std::move(opened));
    }
    return lists;
}

BaghornPurchaseDecision BaghornHusbandryGate::can_purchase(const VendorDef& vd, const VendorInventory& inventory,
                                                           const VendorListing& listing, const VendorPlace& place,
                                                           bool enabled) {
    if (enabled && is_baghorn_listing(vd, inventory, listing)) {
        if (!place.expansions.contains(kMasterAnimalHusbandryExpansion))
            return {false, "Requires Master Animal Husbandry Supply I.",
                    "Trainable Alpine Baghorn Crate Mule requires Master Animal Husbandry Supply I"};
        if (!listing.available_at(place)) return {false, {}, {}};
        return {true, {}, {}};
    }
    if (!inventory.available_at(place) || !listing.available_at(place)) return {false, {}, {}};
    return {true, {}, {}};
}

std::optional<std::string> BaghornHusbandryGate::station_refusal(uint64_t recipe_id,
                                                                 std::string_view station_class_path, bool enabled) {
    if (!enabled || recipe_id != kAlpineBaghornRecipe) return std::nullopt;
    if (station_class_path.find("ProcessingStation_AnimalHusbandry_T4") != std::string_view::npos ||
        station_class_path.find("ProcessingStation_AnimalHusbandry_T5") != std::string_view::npos)
        return std::nullopt;
    return "Requires a Master Animal Husbandry station.";
}

}  // namespace aoc::world
