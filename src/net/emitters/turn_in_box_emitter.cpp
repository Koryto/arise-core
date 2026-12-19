// ============================================================================
//  net/emitters/turn_in_box_emitter.cpp -- see turn_in_box_emitter.h and
//  docs/crafting.md C5a for the wire layout and where each bit comes from.
// ============================================================================
#include "net/emitters/turn_in_box_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

void check(const TurnInBoxPlacement& box) {
    if (auto why = TurnInBoxEmitter::refusal(box); !why.empty()) throw std::invalid_argument(why);
}

}  // namespace

FIntrepidNetworkGUID TurnInBoxEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}
FIntrepidNetworkGUID TurnInBoxEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID TurnInBoxEmitter::montage(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kMontageOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID TurnInBoxEmitter::node_plot(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kNodePlotOffset, actor.ServerId, actor.Randomizer};
}

std::array<uint32_t, 4> TurnInBoxEmitter::box_guid_for(uint64_t spawn, uint64_t node) {
    return CraftingStationEmitter::station_guid_for(spawn ^ 0x7B0C5000000007B0ULL, node);
}

std::string TurnInBoxEmitter::refusal(const TurnInBoxPlacement& box) {
    if (!box.actor.ObjectId || (box.actor.ObjectId & 1))
        return "a turn-in box needs a dynamic (even, non-zero) actor NetGUID";
    for (const double v : {box.x_cm, box.y_cm, box.z_cm, box.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            return "a turn-in box needs a finite transform inside the world";
    const auto dot = box.class_path.rfind('.');
    if (box.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > box.class_path.size())
        return "a turn-in box's class is /Game/<package>.<Class>_C";
    if (!(box.box_guid[0] | box.box_guid[1] | box.box_guid[2] | box.box_guid[3]))
        return "a turn-in box needs its InteractableBaseGuid";
    if (!box.node || !box.actor_def || !box.input)
        return "a turn-in box needs its node, its IAD and its input";
    // The rules commission_ic_state and commission_node_plot_state ask of the streams, ahead of them.
    if (auto why = commission_mounted_mode_refusal(box.mounted_interaction_mode); !why.empty()) return why;
    return commission_plot_building_refusal(box.plot, box.building);
}

BunchWriter TurnInBoxEmitter::actor_state(const TurnInBoxPlacement& box) {
    check(box);
    BunchWriter out;
    out.write_bit(0);                             // no checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(box.replicate_movement);
    out.write_sip(7);
    const auto movement = NpcEmitter::rep_movement(box.x_cm, box.y_cm, box.z_cm, box.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);                            // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);
    for (uint32_t i = 0; i < 4; ++i) {           // InteractableBaseGuid.A-D
        out.write_sip(19 + i);
        out.write_uint32(box.box_guid[i]);
    }
    out.write_sip(23);                            // InteractableActorDefId.Guid
    out.write_uint64(box.actor_def);
    out.write_sip(26);                            // InteractableComponent
    write_intrepid_guid(out, interactable(box.actor));
    out.write_sip(27);                            // SynchronizedMontageComponent
    write_intrepid_guid(out, montage(box.actor));
    out.write_sip(28);                            // StatsComponent: none
    write_intrepid_guid(out, FIntrepidNetworkGUID{0, 0, 0});
    out.write_sip(29);                            // Instigators
    out.write_uint16(box.instigators);
    for (uint32_t i = 0; i < box.instigators; ++i) {
        out.write_sip(i + 1);
        write_intrepid_guid(out, FIntrepidNetworkGUID{0, 0, 0});
    }
    out.write_sip(0);
    out.write_sip(0);
    return out;
}

BunchWriter TurnInBoxEmitter::interactable_state(const TurnInBoxPlacement& box, const CraftingStationMaps& maps) {
    check(box);
    CommissionIcState state;
    state.effect_status = box.effect_status;
    state.component_def = box.interaction_def;
    state.input = box.input;
    state.mounted_interaction_mode = box.mounted_interaction_mode;
    commission_ic_maps(state, maps);
    return commission_ic_state(state);
}

BunchWriter TurnInBoxEmitter::node_plot_state(const TurnInBoxPlacement& box) {
    check(box);
    return commission_node_plot_state(box.node, box.plot, box.building);
}

BunchWriter TurnInBoxEmitter::build_payload(const TurnInBoxPlacement& box, const CraftingStationMaps& maps,
                                            size_t& split, bool with_exports) {
    check(box);
    const auto package = box.class_path.substr(0, box.class_path.rfind('.'));
    const auto cdo = "Default__" + box.class_path.substr(box.class_path.rfind('.') + 1);
    const uint64_t cdo_id = box.class_default_id ? box.class_default_id
                                                 : NpcEmitter::asset_object_id(cdo + "@" + package);
    BunchWriter payload;
    if (with_exports) {
        const uint64_t package_id = box.class_package_id ? box.class_package_id
                                                         : NpcEmitter::asset_object_id(package);
        std::vector<ExportEntry> exports;
        ExportEntry class_entry = NpcEmitter::asset_entry(
            {cdo.c_str(), cdo_id, box.class_checksum, /*has_checksum=*/true, /*no_load=*/false});
        class_entry.outer = std::make_unique<ExportEntry>(
            NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
        exports.push_back(std::move(class_entry));
        exports.push_back(NpcEmitter::level_export());
        exports.push_back(protocol::emit::ExportEntry::subobject(interactable(box.actor), box.actor, "InteractableComponent",
                                                                kInteractableChecksum));
        exports.push_back(protocol::emit::ExportEntry::subobject(montage(box.actor), box.actor, "SynchronizedMontageComponent",
                                                                kMontageChecksum));
        exports.push_back(protocol::emit::ExportEntry::subobject(node_plot(box.actor), box.actor, "AoCNodePlot",
                                                                kNodePlotChecksum));
        PackageMapExporter::write_export_section(payload, exports);
        split = payload.bit_pos();
    } else {
        split = 0;  // a dormancy reopen: no section, as a station's (PlotActorEmitter::station_payload)
    }

    write_intrepid_guid(payload, box.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, box.x_cm, box.y_cm, box.z_cm, box.yaw_deg);

    const BunchWriter actor = actor_state(box);
    payload.write_bit(1);
    payload.write_bit(1);
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());
    const auto stable_block = [&](const FIntrepidNetworkGUID& component, const BunchWriter& state) {
        payload.write_bit(1);                     // rep layout
        payload.write_bit(0);                     // a sub-object
        write_intrepid_guid(payload, component);
        payload.write_bit(1);                     // stably named
        payload.write_sip(state.bit_pos());
        payload.write_bit_range(state.data(), 0, state.bit_pos());
    };
    stable_block(interactable(box.actor), interactable_state(box, maps));
    stable_block(node_plot(box.actor), node_plot_state(box));
    return payload;
}

std::vector<BunchWriter> TurnInBoxEmitter::build_open(const TurnInBoxPlacement& box, uint32_t channel,
                                                      uint32_t ch_sequence, const CraftingStationMaps& maps,
                                                      bool with_exports) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid turn-in box channel");
    size_t split = 0;
    const auto payload = build_payload(box, maps, split, with_exports);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
