// ============================================================================
//  net/emitters/quest_object_emitter.cpp -- see quest_object_emitter.h for
//  the wire layout and where each bit comes from.
// ============================================================================
#include "net/emitters/quest_object_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/emitters/commission_board_emitter.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::NpcInteractableCodec;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

void check(const QuestObjectActor& object) {
    if (!object.actor.ObjectId || (object.actor.ObjectId & 1))
        throw std::invalid_argument("a quest object needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {object.x_cm, object.y_cm, object.z_cm, object.pitch_deg, object.yaw_deg, object.roll_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a quest object needs a finite transform inside the world");
    const auto dot = object.class_path.rfind('.');
    if (object.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > object.class_path.size())
        throw std::invalid_argument("a quest object's class is /Game/<package>.<Class>_C");
    // A plain Actor sends no h19-h22 (the banner's and the barricade's blocks carry none), so it needs no base guid.
    if (!object.plain_actor && !(object.base_guid[0] | object.base_guid[1] | object.base_guid[2] | object.base_guid[3]))
        throw std::invalid_argument("a quest object needs its InteractableBaseGuid");
    if (object.ic_rep_layout_bits > object.ic_rep_layout.size() * 8)
        throw std::invalid_argument("a quest object's IC layout is shorter than its bits");
    if (!object.ic_rep_layout_bits && !object.ic.has_inputs)
        throw std::invalid_argument("a quest object's IC needs its inputs");
    if (object.plain_actor) {
        // The board's IC (commission_ic_state) carries the ICD and one PID, and nothing of the family's: no retail
        // layout, no icon, no fail message, no second input, and no actor def (a plain Actor has no h23 for it).
        if (object.ic_rep_layout_bits || object.actor_def)
            throw std::invalid_argument("a plain-Actor quest object has no retail IC layout and no actor def on the wire");
        if (!object.ic.inputs[0] || object.ic.inputs[1] || object.ic.inputs[2] || object.ic.inputs[3])
            throw std::invalid_argument("a plain-Actor quest object's IC carries one input, the first");
        for (size_t i = 0; i < 4; ++i)
            if (object.ic.icons[i] || object.ic.fail_messages[i])
                throw std::invalid_argument("a plain-Actor quest object's IC carries no icon and no fail message");
    }
}

// UInteractableComponent's class, which a runtime IC names (interactable_component_class.h).
FIntrepidNetworkGUID plain_ic_class() {
    return FIntrepidNetworkGUID{protocol::emit::InteractableComponentClass::kClassGuid, 0, 0};
}

// [rep layout?][0 not the actor][GUID][1 stably named][SIP bits][bits].
void append_component_block(BunchWriter& out, const FIntrepidNetworkGUID& component, const BunchWriter& state,
                            bool rep_layout = true) {
    out.write_bit(rep_layout ? 1 : 0);
    out.write_bit(0);
    write_intrepid_guid(out, component);
    out.write_bit(1);
    out.write_sip(state.bit_pos());
    out.write_bit_range(state.data(), 0, state.bit_pos());
}

}  // namespace

FIntrepidNetworkGUID QuestObjectEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}
FIntrepidNetworkGUID QuestObjectEmitter::montage(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kMontageOffset, actor.ServerId, actor.Randomizer};
}

ExportEntry QuestObjectEmitter::class_export(const std::string& cdo_name, uint64_t cdo_id, uint32_t checksum,
                                             const std::string& package, uint64_t package_id) {
    ExportEntry entry = NpcEmitter::asset_entry(
        {cdo_name.c_str(), cdo_id, checksum, /*has_checksum=*/checksum != 0, /*no_load=*/false});
    entry.outer = std::make_unique<ExportEntry>(
        NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
    return entry;
}

BunchWriter QuestObjectEmitter::actor_state(const QuestObjectActor& object) {
    check(object);
    BunchWriter out;
    out.write_bit(0);                             // no checksum
    out.write_sip(1);
    out.write_uint32(0);                          // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(1);                             // bReplicateMovement
    out.write_sip(7);                             // ReplicatedMovement: all three axes, no velocity
    const auto movement = NpcEmitter::rep_movement(object.x_cm, object.y_cm, object.z_cm, object.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber, object.pitch_deg,
                                                   object.roll_deg);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);                            // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);                    // every plain actor's twelve bits (docs/embersprings.md)
    if (object.plain_actor) {                     // the banner's and the barricade's end here (pkt443, pkt122)
        out.write_sip(0);
        return out;
    }
    for (uint32_t i = 0; i < 4; ++i) {           // InteractableBaseGuid.A-D
        out.write_sip(19 + i);
        out.write_uint32(object.base_guid[i]);
    }
    if (object.actor_def) {
        out.write_sip(23);                        // InteractableActorDefId.Guid
        out.write_uint64(object.actor_def);
    }
    out.write_sip(26);                            // InteractableComponent
    write_intrepid_guid(out, interactable(object.actor));
    out.write_sip(27);                            // SynchronizedMontageComponent
    write_intrepid_guid(out, montage(object.actor));
    out.write_sip(28);                            // StatsComponent: none
    write_intrepid_guid(out, FIntrepidNetworkGUID{0, 0, 0});
    out.write_sip(0);
    return out;
}

protocol::emit::StateMapItem QuestObjectEmitter::map_item(const QuestObjectMaps& maps, size_t n, bool gameplay) {
    if (!maps.viewer || n >= maps.entries.size()) throw std::invalid_argument("no viewer, or no such input");
    const auto& e = maps.entries[n];
    const bool value = gameplay ? (e.visible && e.usable) : e.visible;
    return {static_cast<uint32_t>(n + 1), e.zone, {{*maps.viewer, value}}};
}

BunchWriter QuestObjectEmitter::interactable_state(const QuestObjectActor& object, const QuestObjectMaps& maps) {
    check(object);
    if (object.plain_actor) {
        // The commission board's IC: the same writer, the chest's ICD and PID, no h3, and the viewer's maps by input.
        CommissionIcState state;
        state.component_def = object.ic.component_def.value_or(0);
        state.input = object.ic.inputs[0];
        state.visible.array_key = state.gameplay.array_key = maps.array_key;
        if (maps.viewer)
            for (size_t n = 0; n < maps.entries.size(); ++n) {
                state.visible.items.push_back(map_item(maps, n, false));
                state.gameplay.items.push_back(map_item(maps, n, true));
            }
        return commission_ic_state(state);
    }
    BunchWriter out;
    if (object.ic_rep_layout_bits) {
        out.write_bit_range(object.ic_rep_layout.data(), 0, object.ic_rep_layout_bits);
    } else {
        auto state = object.ic;
        state.rep_layout = true;
        state.visible.reset();
        state.gameplay.reset();
        out = NpcInteractableCodec::write(state);
    }
    protocol::emit::StateMap visible, gameplay;
    visible.array_key = gameplay.array_key = maps.array_key;
    if (maps.viewer)
        for (size_t n = 0; n < maps.entries.size(); ++n) {
            visible.items.push_back(map_item(maps, n, false));
            gameplay.items.push_back(map_item(maps, n, true));
        }
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractVisibleStateMap, visible);
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractGameplayStateMap, gameplay);
    return out;
}

BunchWriter QuestObjectEmitter::build_payload(const QuestObjectActor& object, const QuestObjectMaps& maps,
                                              size_t& split) {
    check(object);
    const auto dot = object.class_path.rfind('.');
    const std::string package = object.class_path.substr(0, dot);
    const std::string cdo = "Default__" + object.class_path.substr(dot + 1);
    const uint64_t cdo_id = NpcEmitter::asset_object_id(cdo + "@" + package);
    const uint64_t package_id = NpcEmitter::asset_object_id(package);
    std::vector<ExportEntry> exports;
    exports.push_back(class_export(cdo, cdo_id, object.class_checksum, package, package_id));
    exports.push_back(NpcEmitter::level_export());
    if (object.plain_actor) {
        // The IC is made from its class, as a board's and a trader's (commission_board_emitter.cpp).
        exports.push_back(protocol::emit::InteractableComponentClass::export_entry());
    } else {
        exports.push_back(ExportEntry::subobject(interactable(object.actor), object.actor, "InteractableComponent",
                                           kInteractableChecksum));
        exports.push_back(ExportEntry::subobject(montage(object.actor), object.actor, "SynchronizedMontageComponent",
                                           kMontageChecksum));
    }
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    split = payload.bit_pos();

    write_intrepid_guid(payload, object.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});           // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, object.x_cm, object.y_cm, object.z_cm, object.yaw_deg, 1.0,
                                      object.pitch_deg, object.roll_deg);
    const BunchWriter actor = actor_state(object);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(1);                                   // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());
    if (object.plain_actor)
        protocol::emit::append_dynamic_component_block(payload, interactable_state(object, maps), interactable(object.actor),
                                                       plain_ic_class());
    else
        append_component_block(payload, interactable(object.actor), interactable_state(object, maps));
    return payload;
}

std::vector<BunchWriter> QuestObjectEmitter::build_open(const QuestObjectActor& object, uint32_t channel,
                                                        uint32_t ch_sequence, const QuestObjectMaps& maps) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid quest object channel");
    size_t split = 0;
    const auto payload = build_payload(object, maps, split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

BunchWriter QuestObjectEmitter::ic_block(const QuestObjectActor& object, const BunchWriter& body, bool rep_layout) {
    // A map delta (NpcInteractableCodec::map_delta) has no rep layout, and
    // its block's header says so (the pickups' greying, world_pickups.inl).
    // A dynamic IC names its class in every block it is sent, not in the open alone (the board's, the trader's).
    BunchWriter block;
    if (object.plain_actor)
        protocol::emit::append_dynamic_component_block(block, body, interactable(object.actor), plain_ic_class(),
                                                       rep_layout);
    else
        append_component_block(block, interactable(object.actor), body, rep_layout);
    return block;
}

}}  // namespace aoc::net
