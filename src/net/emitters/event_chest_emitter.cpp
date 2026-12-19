// ============================================================================
//  net/emitters/event_chest_emitter.cpp -- see event_chest_emitter.h for the
//  wire layout and where each bit comes from.
// ============================================================================
#include "net/emitters/event_chest_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/npc_interactable_codec.h"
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

// AActor's handles the chest sends (ElevatorShaftEmitter's numbers, retail's pkt345 values).
constexpr uint32_t kAuthServerId = 1, kRemoteRole = 8, kRole = 16, kSimulatedProxy = 1, kRoleValue = 4;
constexpr uint32_t kBaseGuidFirst = 19;
// USceneComponent's: AttachParent, AttachChildren, RelativeLocation, RelativeRotation, and the lid's h13.
constexpr uint32_t kAttachParent = 3, kAttachChildren = 5, kRelativeLocation = 6, kRelativeRotation = 7, kLidFlag = 13;

void check(const EventChestPlacement& c) {
    if (const auto why = EventChestEmitter::refusal(c); !why.empty()) throw std::invalid_argument(why);
}

FIntrepidNetworkGUID offset(const FIntrepidNetworkGUID& actor, uint64_t by) {
    return {actor.ObjectId + by, actor.ServerId, actor.Randomizer};
}

}  // namespace

FIntrepidNetworkGUID EventChestEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return offset(actor, kInteractableOffset);
}
FIntrepidNetworkGUID EventChestEmitter::root(const FIntrepidNetworkGUID& actor) { return offset(actor, kRootOffset); }
FIntrepidNetworkGUID EventChestEmitter::top(const FIntrepidNetworkGUID& actor) { return offset(actor, kTopOffset); }
FIntrepidNetworkGUID EventChestEmitter::map_registration(const FIntrepidNetworkGUID& actor) {
    return offset(actor, kMapRegistrationOffset);
}
FIntrepidNetworkGUID EventChestEmitter::chest_bottom(const EventChestPlacement& chest) {
    return chest.chest_bottom ? *chest.chest_bottom : offset(chest.actor, kChestBottomOffset);
}

std::string EventChestEmitter::refusal(const EventChestPlacement& c) {
    if (!c.actor.ObjectId || (c.actor.ObjectId & 1)) return "a reward chest needs a dynamic (even, non-zero) actor NetGUID";
    for (const double v : {c.x_cm, c.y_cm, c.z_cm})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0) return "a reward chest needs a finite point inside the world";
    const auto dot = c.class_path.rfind('.');
    if (c.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > c.class_path.size())
        return "a reward chest's class is /Game/<package>.<Class>_C";
    if (!(c.base_guid[0] | c.base_guid[1] | c.base_guid[2] | c.base_guid[3]))
        return "a reward chest needs its InteractableBaseGuid";
    if (!c.component_def || !c.input) return "a reward chest needs its ICD and its input's PID";
    if (!chest_bottom(c).ObjectId) return "a reward chest needs Chest_Bottom's NetGUID";
    return {};
}

BunchWriter EventChestEmitter::actor_state(const EventChestPlacement& c) {
    check(c);
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kAuthServerId);
    out.write_uint32(0);
    out.write_sip(kRemoteRole);
    out.write_bits(kSimulatedProxy, 3);
    out.write_sip(kRole);
    out.write_bits(kRoleValue, 3);
    for (uint32_t i = 0; i < 4; ++i) {
        out.write_sip(kBaseGuidFirst + i);
        out.write_uint32(c.base_guid[i]);
    }
    out.write_sip(0);
    return out;
}

BunchWriter EventChestEmitter::interactable_state(const EventChestPlacement& c,
                                                  const std::optional<std::array<uint32_t, 4>>& viewer) {
    using protocol::emit::NpcInteractableCodec;
    check(c);
    protocol::emit::InteractableState state;
    state.component_def = c.component_def;
    state.has_inputs = true;
    state.inputs[0] = c.input;
    state.input_states = true;  // PublicInteraction on the four inputs
    if (viewer) {
        // Both maps name the viewer on input 0, visible and usable (the header's "The viewer's maps"): on a client a
        // missing gameplay entry is false. Without a viewer neither map is sent, as in pkt345.
        protocol::emit::StateMap map;
        map.array_key = kMapArrayKey;
        map.items.push_back({kMapReplicationId, kMapInputKey, {{*viewer, true}}});
        state.visible = map;
        state.gameplay = map;
    }
    return NpcInteractableCodec::write(state);
}

BunchWriter EventChestEmitter::root_state(const EventChestPlacement& c) {
    check(c);
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kAttachChildren);
    out.write_uint16(2);
    out.write_sip(1);
    write_intrepid_guid(out, chest_bottom(c));
    out.write_sip(2);
    write_intrepid_guid(out, {});  // the null reference
    out.write_sip(0);              // end of the array
    out.write_sip(kRelativeLocation);
    out.write_double(c.x_cm);
    out.write_double(c.y_cm);
    out.write_double(c.z_cm);
    out.write_sip(kRelativeRotation);
    out.write_bits(0, 3);  // FRotator compressed: no pitch, yaw or roll
    out.write_sip(0);
    return out;
}

BunchWriter EventChestEmitter::top_state(const EventChestPlacement& c) {
    check(c);
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kAttachParent);
    write_intrepid_guid(out, chest_bottom(c));
    out.write_sip(kLidFlag);
    out.write_bit(1);
    out.write_sip(0);
    return out;
}

BunchWriter EventChestEmitter::used_state(uint32_t status, const FIntrepidNetworkGUID& by) {
    protocol::emit::InteractableState state;
    state.effect_count = protocol::emit::NpcInteractableCodec::kInputCount;
    auto& effect = state.effect_statuses[0];
    effect.status = status;
    effect.was_interacted_with = true;
    effect.interacting_player = by;
    return protocol::emit::NpcInteractableCodec::write(state);
}

BunchWriter EventChestEmitter::used_block(const EventChestPlacement& c, uint32_t status, const FIntrepidNetworkGUID& by) {
    check(c);
    BunchWriter block;
    protocol::emit::append_dynamic_component_block(
        block, used_state(status, by), interactable(c.actor),
        FIntrepidNetworkGUID{protocol::emit::InteractableComponentClass::kClassGuid, 0, 0}, true);
    return block;
}

BunchWriter EventChestEmitter::build_payload(const EventChestPlacement& c, size_t& split, bool with_exports,
                                             const std::optional<std::array<uint32_t, 4>>& viewer) {
    check(c);
    const auto dot = c.class_path.rfind('.');
    const auto package = c.class_path.substr(0, dot);
    const auto cdo = "Default__" + c.class_path.substr(dot + 1);
    const uint64_t cdo_id = c.class_default_id ? c.class_default_id : NpcEmitter::asset_object_id(cdo + "@" + package);
    BunchWriter payload;
    split = 0;
    if (with_exports) {
        const uint64_t package_id = c.class_package_id ? c.class_package_id : NpcEmitter::asset_object_id(package);
        std::vector<ExportEntry> exports;
        // The class default with its package, flags 5 each; no level entry (pkt345).
        ExportEntry class_entry = ExportEntry::asset(cdo_id, cdo, c.class_checksum);
        class_entry.has_checksum = true;
        class_entry.outer = std::make_unique<ExportEntry>(ExportEntry::asset(package_id, package));
        class_entry.outer->has_checksum = true;
        exports.push_back(std::move(class_entry));
        exports.push_back(ExportEntry::subobject(chest_bottom(c), c.actor, kChestBottomPath, kSceneComponentChecksum));
        exports.push_back(ExportEntry::subobject(root(c.actor), c.actor, kRootPath, kSceneComponentChecksum));
        exports.push_back(ExportEntry::subobject(top(c.actor), c.actor, kTopPath, kSceneComponentChecksum));
        exports.push_back(
            ExportEntry::subobject(map_registration(c.actor), c.actor, kMapRegistrationPath, kMapRegistrationChecksum));
        // Not in pkt345: retail's client had the IC's class from earlier in its session, which ours need not have --
        // the IC block names the class by GUID alone, and a client that was never sent it drops the connection
        // (ReadContentBlockHeader: Unable to read sub-object class; the first loot pile open's, docs/gathering-wire.md).
        // Sent with every open, as a quest object's, a board's and a trader's are (wire review, HIGH).
        exports.push_back(protocol::emit::InteractableComponentClass::export_entry());
        PackageMapExporter::write_export_section(payload, exports);
        split = payload.bit_pos();
    }

    write_intrepid_guid(payload, c.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});  // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, c.x_cm, c.y_cm, c.z_cm, 0, 1.0, NpcEmitter::ZeroRotation::Omitted);

    const BunchWriter actor = actor_state(c);
    payload.write_bit(1);  // a rep layout stream
    payload.write_bit(1);  // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());

    protocol::emit::append_dynamic_component_block(
        payload, interactable_state(c, viewer), interactable(c.actor),
        FIntrepidNetworkGUID{protocol::emit::InteractableComponentClass::kClassGuid, 0, 0}, true);
    const auto root_body = root_state(c);
    protocol::emit::append_component_block(payload, root_body, root(c.actor).ObjectId, true, c.actor.ServerId,
                                           c.actor.Randomizer);
    const auto top_body = top_state(c);
    protocol::emit::append_component_block(payload, top_body, top(c.actor).ObjectId, true, c.actor.ServerId,
                                           c.actor.Randomizer);
    const BunchWriter empty;
    protocol::emit::append_component_block(payload, empty, map_registration(c.actor).ObjectId, false,
                                           c.actor.ServerId, c.actor.Randomizer);
    return payload;
}

std::vector<BunchWriter> EventChestEmitter::build_open(const EventChestPlacement& c, uint32_t channel,
                                                       uint32_t ch_sequence, bool with_exports,
                                                       const std::optional<std::array<uint32_t, 4>>& viewer) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid reward chest channel");
    size_t split = 0;
    const auto payload = build_payload(c, split, with_exports, viewer);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
