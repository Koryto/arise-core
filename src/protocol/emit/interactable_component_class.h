#pragma once
// The UInteractableComponent class, as an open exports it before a
// dynamically created InteractableComponent sub-object can name it by class
// (component_block.h `append_dynamic_component_block`). A stably named IC --
// a mount's, a shrine's -- resolves by name under its actor and needs none of
// this; an NPC's is not in its Blueprint, so the client makes it from this
// class, as it made the retail Caravan Master's
// (captured_npc_ic_vendor_lraven_pkt1145.meta.txt [132,260): class guid
// 8542084888825683641/0/0).
//
// The same constants and the same export entry as origin/develop's
// `LootPileCodec::kInteractableComponentClassGuid`, `class_export_entry` and
// `interactable_component_export()` (protocol/emit/loot_pile_codec.h there),
// copied rather than taken whole: that codec needs more of develop than this
// branch has. Develop assembled the entry from a PlayerLootPile's own export
// section (captured_loot_class_exports_ashesfinalui_pkt4119.meta.txt
// [1057,2521)), and its hunting carcass opened with it live on 2026-09-24
// (docs/gathering-wire.md "Hunting carcass" there): the client resolved the
// class and parsed the component with no RepIndex errors.
#include "protocol/emit/package_map_exporter.h"

#include <cstdint>
#include <memory>
#include <utility>

namespace aoc::protocol::emit {

struct InteractableComponentClass {
    // UInteractableComponent's class NetGUID, ServerId and Randomizer 0.
    static constexpr uint64_t kClassGuid = 8542084888825683641ULL;
    // Its network checksum, as the PlayerLootPile's export carries it.
    static constexpr uint32_t kClassChecksum = 0x8163c481u;
    // /Script/GameSystemsPlugin, the class's outer: net/bootstrap/
    // netguid_allocator.h's kGameSystemsPlugin -- a copy, not an include,
    // because `protocol/` does not depend on `net/`. The bootstrap exports
    // the package, so the entry names it by GUID alone.
    static constexpr uint64_t kGameSystemsPluginObjectId = 158953490572197689ULL;

    // [class guid][flags 5: path + checksum][outer: the package by GUID,
    // no path][FString "InteractableComponent"][u32 checksum].
    static ExportEntry export_entry() {
        ExportEntry package_by_guid;
        package_by_guid.guid.ObjectId = kGameSystemsPluginObjectId;
        package_by_guid.has_path = false;
        package_by_guid.has_checksum = true;  // cosmetic: no checksum bytes follow when has_path is 0
        ExportEntry entry = ExportEntry::asset(kClassGuid, "InteractableComponent", kClassChecksum);
        entry.outer = std::make_unique<ExportEntry>(std::move(package_by_guid));
        return entry;
    }
};

}  // namespace aoc::protocol::emit
