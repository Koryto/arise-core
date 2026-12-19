#pragma once
// Owner rule (2026-12-13): the Alpine Baghorn Crate Mule must run strictly through
// Master Animal Husbandry rather than Master Farming Supply.
//
// In retail's CacheDB.dbc (CL439850), Trainable Alpine Baghorn Crate Mule sits in
// Farming_Vendor_T3 (gated by Master Farming Supply I) while AnimalHusbandry_Vendor_T3
// has zero listings, and AnimalHusbandry_T3_Train_AlpineBaghorn_CrateMule is a T3
// (Journeyman) recipe usable at the base Agricultural Supply T3 station.
//
// This policy keeps design/vendors.json untouched (pure CacheDB mirror) and enforces:
//   1. Vendor visibility (ClientOpenVendor, RPC 205): on Farming_Vendor_T3, Trainable
//      Alpine Baghorn Crate Mule is hidden unless Master Animal Husbandry Supply I is
//      built on the plot; if Master Animal Husbandry Supply I is built without Master
//      Farming Supply I, Farming_Vendor_T3 opens with all non-Baghorn listings hidden.
//   2. Vendor purchase (684): Trainable Alpine Baghorn Crate Mule requires Master
//      Animal Husbandry Supply I (not Master Farming Supply I).
//   3. Processing station queue (943): AnimalHusbandry_T3_Train_AlpineBaghorn_CrateMule
//      requires a Master (T4) or Grand Master (T5) Animal Husbandry station.
#include "world/vendor_catalog.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

struct BaghornPurchaseDecision {
    bool allowed = true;
    std::string callout;  // non-empty when the gate itself specifies the player-facing message
    std::string reason;
};

class BaghornHusbandryGate {
public:
    static constexpr uint64_t kFarmingVendorDef = 0x5429e6eaedcf000cULL;                // ServiceBuilding_AgriculturalSupply_Farming_Vendor
    static constexpr uint64_t kFarmingVendorT3Inventory = 0x5429e55dca2c007eULL;        // Farming_Vendor_T3
    static constexpr uint64_t kTrainableAlpineBaghorn = 0x5429e900d0c60002ULL;          // Resource_Raw_Trainable_AlpineBaghorn_CrateMule
    static constexpr uint64_t kMasterFarmingExpansion = 0x5429e68ecb3b000bULL;          // Servicebuilding_Agricultural_Supply_EXP_0b_Farming_Supply
    static constexpr uint64_t kMasterAnimalHusbandryExpansion = 0x5429e68ed2950011ULL;  // Servicebuilding_Agricultural_Supply_EXP_0c_Animal_Husbandry_Supply
    static constexpr uint64_t kAlpineBaghornRecipe = 0x5429e8e7a7a80760ULL;             // AnimalHusbandry_T3_Train_AlpineBaghorn_CrateMule

    /// Vendor unavailability lists for ClientOpenVendor (RPC 205), decoupling Baghorn from
    /// Master Farming Supply I and tying it exclusively to Master Animal Husbandry Supply I.
    /// When `enabled` is false, returns retail VendorCatalog::unavailable unchanged.
    static std::vector<VendorUnavailableList> vendor_unavailable(const VendorDef& vd, const VendorPlace& place,
                                                                 bool enabled = true);

    /// Server-side purchase gate for 684 ServerHandleVendorPurchase.
    /// When `enabled` is false, evaluates retail inventory + listing availability unchanged.
    static BaghornPurchaseDecision can_purchase(const VendorDef& vd, const VendorInventory& inventory,
                                                const VendorListing& listing, const VendorPlace& place,
                                                bool enabled = true);

    /// Server-side station tier gate for 943 ProcessingJobs::queue_job:
    /// returns a player-facing callout when refused, or std::nullopt when allowed (or when `enabled` is false).
    static std::optional<std::string> station_refusal(uint64_t recipe_id, std::string_view station_class_path,
                                                      bool enabled = true);
};

}  // namespace aoc::world
