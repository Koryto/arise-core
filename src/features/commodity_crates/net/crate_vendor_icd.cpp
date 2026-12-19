#include "features/commodity_crates/net/crate_vendor_icd.h"

#include <cstdint>
#include <string>

namespace aoc::commodity_crates {

aoc::world::VendorIcd crate_vendor_icd(const aoc::world::StarterNpcIcd& icd, const Vendor& vendor, bool dialogue) {
    using aoc::world::VendorAction;
    aoc::world::VendorIcd out;
    out.id = icd.id;
    out.name = icd.name;
    out.interact_radius_cm = icd.radius_cm;
    out.interact_tolerance_cm = icd.tolerance_cm;
    // The dialogue input is the one at `vendor.dialogue_zone`, as Sell Crate and the store are the ones at their zones (design/commodity-crates.json "vendors"): zone 2 on every
    // vendor that has one, where retail's opens carry OpenDialogueV2 at h14 [2] of every crate vendor, "6:PID.Guid" of
    // design generator and of the Citizen's, Harbor's and Guild's. The starter NPCs' handler takes
    // the dialogue from design/starter-npcs.json "open_dialogue_pid" (StarterNpcCatalog::dialogue_input); test_crate_vendor_icd holds the two to the one input.
    for (const auto& input : icd.inputs) {
        const auto zone = static_cast<uint16_t>(input.zone);
        VendorAction action = VendorAction::Unknown;
        if (zone == vendor.sell_zone)
            action = VendorAction::SellCrate;
        else if (vendor.store_zone && *vendor.store_zone == zone)
            action = VendorAction::OpenVendor;
        else if (dialogue && vendor.dialogue_zone && *vendor.dialogue_zone == zone)
            action = VendorAction::Dialogue;
        else
            continue;
        out.inputs.push_back({zone, input.pid, input.pid_name, action});
        // The FailMessage of the vendor's row for this input (h14 leaf 25): what the client shows when the input's predicate fails. Retail sends it on the Guild's Sell Crate and store inputs
        // (design generator:92, the Guild fixture's leaves 25) and on the Construction Crate Vendor's Sell Crate (docs/harbours.md:619-620); the other vendors' rows have none.
        const std::string* text = nullptr;
        const FailMessageId* id = nullptr;
        if (action == VendorAction::SellCrate) {
            text = &vendor.sell_fail_message;
            id = &vendor.sell_fail_id;
        } else if (action == VendorAction::OpenVendor) {
            text = &vendor.store_fail_message;
            id = &vendor.store_fail_id;
        }
        if (text && !text->empty()) {
            // The FText's namespace goes out in brackets, as the Guild fixture's leaf 25 has it (guild_commodity_services_open_crafting_pkt9733_8068b.decoded.json:49).
            out.inputs.back().fail_source = *text;
            out.inputs.back().fail_namespace = "[" + id->text_namespace + "]";
            out.inputs.back().fail_key = id->key;
        }
    }
    return out;
}

}  // namespace aoc::commodity_crates
