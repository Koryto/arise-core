#pragma once
// The Artisan Commodity Vendor's InteractableComponent in each IC variant
// (world/trader_ic_variant.h), and what a 78 on it asks for in each
// (docs/trading.md, "No prompt: IC variants"; the shapes and their evidence
// are design generator, "Shapes to try").
//
// What every retail commodity vendor sends and M1 did not (38 retail opens
// of the trader's six sibling ICDs, decoded to the last bit):
// * each input's icon beside its PID in h14;
// * h9 as an empty array;
// * the maps per player, input by input: Gameplay true for every input;
//   Visible true for the inputs with no predicate, and for Sell Crate
//   nothing until the server has looked at the player's back, then true
//   while a starter crate is on it and false after (Sportfishing pkt265,
//   566, 758 flip it crate by crate);
// * InteractInfo filled: the appearance component, the population record
//   and asset.
// Retail never lists the viewer in an open -- players are listed once near
// -- and the client reads a missing entry as "ask the input's own
// predicate", so "retail_unlisted" sends the maps empty.
#include "protocol/emit/npc_interaction.h"
#include "world/npc.h"
#include "world/trade_catalog.h"
#include "world/trader_ic_variant.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {

/// The control shape (vendor_ic README shape 5): origin/develop's hunting
/// carcass IC, which showed F live on 2026-09-24 -- the Caravan Master's ICD
/// (ICD_ServiceBuildingNPC_Caravansary_CaravanMaster_Interaction) and its one
/// input, OpenDialogueV2, keyed 0 in both maps.
inline constexpr uint64_t kCaravanMasterIcd = 0x5429e874ee5100ecULL;
inline constexpr uint64_t kOpenDialogueV2 = 0x5429e8359f1b0007ULL;

/// What is on the viewer's back, as "Sell Crate"'s own predicate asks it:
/// HasValidEquipment(CargoHold) && EquippedItemInSlotHasTag(CargoHold,
/// "Item.Crate.Commodity.Starter") -- and, this server's own rule
/// (TradeSettings::allow_home_sale), whether that crate was packed at this
/// trader's own outpost, where it is not sold.
enum class TraderBack { Empty, SellableCrate, OtherCrate, HomeCrate };

/// The crate on a back as every trader sees it: whether Sell Crate's
/// predicate takes it, and the node it names as its origin
/// (NodeGuidPurchasedFrom; 0 when it names none).
struct BackCrate {
    bool present = false;
    bool starter = false;
    uint64_t origin = 0;
};

/// That crate at the trader of outpost node `node`. A crate that names no
/// origin is no outpost's own.
inline TraderBack trader_back(const BackCrate& crate, uint64_t node, bool allow_home_sale) {
    if (!crate.present) return TraderBack::Empty;
    if (!crate.starter) return TraderBack::OtherCrate;
    if (!allow_home_sale && crate.origin && crate.origin == node) return TraderBack::HomeCrate;
    return TraderBack::SellableCrate;
}

/// What the "retail" variant's InteractVisibleStateMap says of Sell Crate
/// at open: nothing for an empty back, which leaves the prompt to the
/// input's own predicate, as retail's opens do; true with a starter crate
/// on the back, false with any other or with one of this trader's own.
inline std::optional<bool> retail_sell_crate_shown(TraderBack back) {
    if (back == TraderBack::Empty) return std::nullopt;
    return back == TraderBack::SellableCrate;
}

/// What a "retail" IC that shows `shown` of Sell Crate has to be told once
/// the back is `back`: the new value, or nothing when it says so already.
/// Once listed the item stays -- a sale turns it false, as retail's
/// Sportfishing vendor does (pkt265) -- so an empty back after a crate is
/// false, not a deleted item.
inline std::optional<bool> retail_sell_crate_update(std::optional<bool> shown, TraderBack back) {
    std::optional<bool> wanted = retail_sell_crate_shown(back);
    if (!wanted && shown) wanted = false;
    if (!wanted || wanted == shown) return std::nullopt;
    return wanted;
}

/// The trader's InteractableComponent in `variant`, for a viewer whose back
/// holds `back`. Its InteractInfo is `trader_interact_info`'s. The viewer's
/// own FGuid goes in when the open is built for them
/// (NpcInteractableCodec::state).
inline NpcPlacement::Interactable trader_interactable(TraderIcVariant variant, const TradeVendor& vendor,
                                                       TraderBack back = TraderBack::Empty) {
    NpcPlacement::Interactable out;
    std::array<uint64_t, 4> ids{};
    std::array<std::optional<protocol::emit::InteractionIcon>, 4> icons{};
    std::array<TradeAction, 4> actions{TradeAction::Unknown, TradeAction::Unknown, TradeAction::Unknown,
                                       TradeAction::Unknown};
    for (const auto& input : vendor.inputs) {
        if (input.zone >= 4) continue;
        ids[input.zone] = input.id;
        actions[input.zone] = input.action;
        if (!input.icon_package.empty())
            icons[input.zone] = protocol::emit::InteractionIcon{input.icon_package, input.icon_asset, false};
    }
    std::vector<int64_t> open_vendor;
    for (int64_t zone = 0; zone < 4; ++zone)
        if (ids[zone] && actions[zone] == TradeAction::OpenVendor) open_vendor.push_back(zone);
    switch (variant) {
    case TraderIcVariant::Retail: {
        out.component_def = vendor.interaction_def;
        out.inputs = ids;
        out.icons = icons;
        out.channeling = true;
        // Input by input, in index order as retail's items are (Citizen
        // rogue pkt1923: visible k0 0, k1 1, k2 1; gameplay k0..k2 1).
        std::vector<protocol::emit::InteractionMapEntry> visible, gameplay;
        const auto shown = retail_sell_crate_shown(back);
        for (int64_t zone = 0; zone < 4; ++zone) {
            if (!ids[zone]) continue;
            gameplay.push_back({zone, true});
            if (actions[zone] != TradeAction::SellCrate) visible.push_back({zone, true});
            else if (shown) visible.push_back({zone, *shown});
        }
        out.visible = std::move(visible);
        out.gameplay = std::move(gameplay);
        break;
    }
    case TraderIcVariant::RetailUnlisted:
        out.component_def = vendor.interaction_def;
        out.inputs = ids;
        out.icons = icons;
        out.channeling = true;
        out.visible.emplace();
        out.gameplay.emplace();
        break;
    case TraderIcVariant::Single:
        out.component_def = vendor.interaction_def;
        for (const auto zone : open_vendor) {
            out.inputs[zone] = ids[zone];
            out.icons[zone] = icons[zone];
        }
        out.visible_inputs = open_vendor;
        break;
    case TraderIcVariant::M1Icons:
        out.component_def = vendor.interaction_def;
        out.inputs = ids;
        out.icons = icons;
        out.visible_inputs = open_vendor;
        break;
    case TraderIcVariant::M1:
        out.component_def = vendor.interaction_def;
        out.inputs = ids;
        out.visible_inputs = open_vendor;
        break;
    case TraderIcVariant::Carcass:
        out.component_def = kCaravanMasterIcd;
        out.inputs = {kOpenDialogueV2, 0, 0, 0};
        out.visible_inputs = {0};
        break;
    }
    return out;
}

/// The population record and asset the trader's InteractInfo names in `variant`
/// (NpcPlacement::interact_info): the two "retail" variants send the vendor's
/// spawn and `pop_asset`, as retail's commodity vendors do, and every other
/// variant leaves them empty, which binds InteractInfo empty.
inline protocol::emit::NpcInteractInfo trader_interact_info(TraderIcVariant variant, const TradeVendor& vendor,
                                                            uint64_t pop_asset) {
    protocol::emit::NpcInteractInfo out;
    const bool retail = variant == TraderIcVariant::Retail || variant == TraderIcVariant::RetailUnlisted;
    if (retail && vendor.spawn && pop_asset) {
        out.pop_instance = vendor.spawn;
        out.pop_asset = pop_asset;
    }
    return out;
}

/// What the server gives a trader's population row (trading.cpp `stamp_trader`, and the tests with it): its
/// InteractableComponent and InteractInfo in `variant` for `back`, and its outpost's node as the AssociatedNode
/// its open names (BaseCharacterInfo h21, NpcPlacement::associated_node), whose tax table the store asks for
/// with a 530 and shows the tax from. False, and the row untouched, for a row that is no trader's of `catalog`.
inline bool stamp_trader_placement(NpcPlacement& placement, const TradeCatalog& catalog, TraderIcVariant variant,
                                   TraderBack back = TraderBack::Empty) {
    const auto* outpost = catalog.outpost_for_trader(placement.id);
    if (!outpost) return false;
    placement.interactable = trader_interactable(variant, catalog.vendor(), back);
    placement.interact_info = trader_interact_info(variant, catalog.vendor(), placement.definition_guid);
    placement.associated_node = static_cast<int64_t>(outpost->node);
    return true;
}

/// The index of the vendor's Sell Crate input, the map key it is listed
/// under; nothing when it has none.
inline std::optional<int64_t> sell_crate_zone(const TradeVendor& vendor) {
    for (const auto& input : vendor.inputs)
        if (input.zone < 4 && input.action == TradeAction::SellCrate) return input.zone;
    return std::nullopt;
}

/// The ReplicationID Sell Crate's item has, or gets, in the
/// InteractVisibleStateMap `interactable` opened with: its place in the
/// list when it went out at open (NpcInteractableCodec::state numbers item n
/// `n + 1`), else the next after the list's last, where a later delta adds
/// it. Zero for an IC with no such map.
inline uint32_t sell_crate_replication_id(const NpcPlacement::Interactable& interactable, int64_t zone) {
    if (!interactable.visible) return 0;
    const auto& visible = *interactable.visible;
    for (size_t n = 0; n < visible.size(); ++n)
        if (visible[n].key == zone) return static_cast<uint32_t>(n + 1);
    return static_cast<uint32_t>(visible.size() + 1);
}

/// What a 78 on the trader asks for, read by the variant its IC went out
/// in. Every variant that sends the trader's own ICD is read by that ICD's
/// input list, the ZoneID being the input's index ("single" sends Open
/// Vendor alone, still at index 1). The carcass control's one input is the
/// Caravan Master's dialogue at index 0 -- its 78 carries ZoneID 0, or
/// none -- and stands for the store, or for the sale while a crate Sell
/// Crate takes is on the back.
inline TradeAction trader_action(TraderIcVariant variant, const TradeVendor& vendor, uint16_t zone,
                                 TraderBack back) {
    if (variant == TraderIcVariant::Carcass) {
        if (zone != 0) return TradeAction::Unknown;
        return back == TraderBack::SellableCrate ? TradeAction::SellCrate : TradeAction::OpenVendor;
    }
    for (const auto& input : vendor.inputs)
        if (input.zone == zone) return input.action;
    return TradeAction::Unknown;
}

}  // namespace aoc::world
