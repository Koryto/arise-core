#pragma once
// A reagent or equipment vendor's InteractableComponent (docs/trading.md
// "Vendors"): the traders' "retail" IC variant (world/trader_interactable.h)
// generalised to any ICD.
//
// What retail's single-input service vendors open with (EmberSpring
// pkt1069 and pkt1284, the TextileMill Weaving and Tailoring vendors,
// design generator*_780b.bits):
// * h5, the ICD;
// * h14, four entries, the ICD's input at its index with its PID alone --
//   none of these ICDs names an icon;
// * h15, Public x4;
// * no h9;
// * both maps sent empty ([1][AK][0][0][0]), which leaves every input to its
//   own predicate;
// * InteractInfo filled: the population record and asset, the appearance
//   component, and bExactLocationSpawn for an ExactLocation spawn (298
//   bits).
// Retail also sends h3, a use count that says "interacted with"; develop's
// hunting carcass showed no prompt until h3 went (npc_interactable_codec.h),
// so it is left out here as it is for the traders and the stations.
//
// The maps are config/trade.json's `vendor_ic_maps`: "viewer" (the
// default), input by input {viewer: true} in both -- the shape the traders
// and the stations prompt with on this server --, or "empty", retail's.
#include "world/npc.h"
#include "world/vendor_catalog.h"

#include <optional>
#include <string_view>
#include <vector>

namespace aoc::world {

enum class VendorIcMaps { Viewer, Empty };

inline std::string_view vendor_ic_maps_name(VendorIcMaps maps) {
    return maps == VendorIcMaps::Empty ? "empty" : "viewer";
}
inline std::optional<VendorIcMaps> vendor_ic_maps_named(std::string_view name) {
    if (name == "viewer") return VendorIcMaps::Viewer;
    if (name == "empty") return VendorIcMaps::Empty;
    return std::nullopt;
}

/// An InteractableComponent of `icd`: its inputs and the maps `maps` names
/// (the viewer's own FGuid goes in when the open is built for them,
/// NpcInteractableCodec::state). Its InteractInfo is `vendor_interact_info`'s.
/// An icon goes in DisplayIcon's leaves, or PointSpecificChannelAnimation's
/// when the ICD keeps it there (the Harbor Commodity Vendor's Sell Crate,
/// Corsair docking pkt200). A sale's input (Sell Crate, the Sportfishing
/// Vendor's Fishing Crate Vendor) is left out of the visible map, to its own
/// VisiblePredicate -- a crate of its kind on the back -- unless
/// `sale_inputs_listed` (config/harbours.json sale_input_visible "viewer",
/// docs/harbours.md 4.3); retail lists it only once it has looked at the
/// back (Sportfishing pkt265/566).
inline NpcPlacement::Interactable vendor_interactable(const VendorIcd& icd, VendorIcMaps maps,
                                                      bool sale_inputs_listed = false) {
    NpcPlacement::Interactable out;
    out.component_def = icd.id;
    std::vector<protocol::emit::InteractionMapEntry> visible, entries;
    for (const auto& input : icd.inputs) {
        if (input.zone >= 4) continue;
        out.inputs[input.zone] = input.pid;
        if (!input.icon_package.empty())
            out.icons[input.zone] = protocol::emit::InteractionIcon{input.icon_package, input.icon_asset,
                                                                    input.icon_channel_animation};
#ifdef AOC_NPC_INTERACTION_FAIL_MESSAGES
        if (!input.fail_source.empty())
            out.fail_messages[input.zone] =
                protocol::emit::InteractionFailMessage{input.fail_namespace, input.fail_key, input.fail_source};
#endif
        entries.push_back({input.zone, true});
        if (input.action != VendorAction::SellCrate || sale_inputs_listed) visible.push_back({input.zone, true});
    }
    if (maps == VendorIcMaps::Viewer) {
        out.visible = visible;
        out.gameplay = entries;
    } else {
        out.visible.emplace();
        out.gameplay.emplace();
    }
    return out;
}

/// The InteractInfo of a vendor of population instance `spawn` and asset `asset` (NpcPlacement::interact_info): the
/// two, and whether it is an ExactLocation spawn (bExactLocationSpawn). It has no voice, emote or idle animation of
/// its own: the starting-area catalog gives the ones that have them (world/starter_npc_catalog.h).
inline protocol::emit::NpcInteractInfo vendor_interact_info(uint64_t spawn, uint64_t asset, bool exact_location) {
    protocol::emit::NpcInteractInfo out;
    out.pop_instance = spawn;
    out.pop_asset = asset;
    out.exact_location_spawn = exact_location;
    return out;
}

/// `npc`'s: the same, for a vendor of the population.
inline protocol::emit::NpcInteractInfo vendor_interact_info(const VendorNpc& npc) {
    return vendor_interact_info(npc.spawn, npc.asset, npc.exact_location);
}

/// What the server gives a vendor's population row (vendors.inl `stamp_vendor`, and the tests with it): its
/// InteractableComponent and InteractInfo as above, and its place's node as the AssociatedNode its open names
/// (BaseCharacterInfo h21, NpcPlacement::associated_node), whose tax table the store asks for with a 530 and shows
/// the tax from (R2-11: with none it asks for nothing and shows no tax). False, and the row untouched, for a row that
/// is no vendor's of `catalog` or whose ICD it lacks.
inline bool stamp_vendor_placement(NpcPlacement& placement, const VendorCatalog& catalog, VendorIcMaps maps,
                                   bool sale_inputs_listed = false) {
    const auto* npc = catalog.vendor_for(placement.id);
    const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
    if (!icd) return false;
    placement.interactable = vendor_interactable(*icd, maps, sale_inputs_listed);
    placement.interact_info = vendor_interact_info(*npc);
    placement.associated_node = static_cast<int64_t>(catalog.associated_node(placement.id));
    return true;
}

}  // namespace aoc::world
