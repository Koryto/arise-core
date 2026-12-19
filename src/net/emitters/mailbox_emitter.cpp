// ============================================================================
//  net/emitters/mailbox_emitter.cpp -- see mailbox_emitter.h for the wire
//  layout and where each bit comes from.
// ============================================================================
#include "net/emitters/mailbox_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/guid_bool_map_codec.h"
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

// The IC's one input and the maps' key.
constexpr uint64_t kZone = 0;

void check(const MailboxPlacement& m) {
    if (const auto why = MailboxEmitter::refusal(m); !why.empty()) throw std::invalid_argument(why);
}

}  // namespace

FIntrepidNetworkGUID MailboxEmitter::interactable(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kInteractableOffset, actor.ServerId, actor.Randomizer};
}

std::array<uint32_t, 4> MailboxEmitter::mailbox_guid_for(const std::string& key) {
    const auto lo = NpcEmitter::asset_object_id("mailbox-guid-a:" + key);
    const auto hi = NpcEmitter::asset_object_id("mailbox-guid-b:" + key);
    std::array<uint32_t, 4> guid{static_cast<uint32_t>(lo), static_cast<uint32_t>(lo >> 32), static_cast<uint32_t>(hi),
                                 static_cast<uint32_t>(hi >> 32)};
    // A UUID v4's shape, as retail's: b107c2d4-221b-4dc3-b8e8-76f257212859 has 4 at the version nibble and b at the variant.
    guid[1] = (guid[1] & 0xFFFF0FFFu) | 0x00004000u;
    guid[2] = (guid[2] & 0x3FFFFFFFu) | 0x80000000u;
    return guid;
}

std::string MailboxEmitter::refusal(const MailboxPlacement& m) {
    if (!m.actor.ObjectId || (m.actor.ObjectId & 1)) return "a mailbox needs a dynamic (even, non-zero) actor NetGUID";
    for (const double v : {m.x_cm, m.y_cm, m.z_cm, m.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0) return "a mailbox needs a finite transform inside the world";
    const auto dot = m.class_path.rfind('.');
    if (m.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > m.class_path.size())
        return "a mailbox's class is /Game/<package>.<Class>_C";
    if (!(m.mailbox_guid[0] | m.mailbox_guid[1] | m.mailbox_guid[2] | m.mailbox_guid[3]))
        return "a mailbox needs its MailboxGuid";
    if (!m.input) return "a mailbox needs its input's PID";
    return {};
}

BunchWriter MailboxEmitter::actor_state(const MailboxPlacement& m) {
    check(m);
    // The crafting station's plain-actor layout (CraftingStationEmitter::actor_state, 347 bits in both retail opens): AActor's
    // handles, then the FGuid at h19-h22 (retail's mailbox carries its MailboxGuid there).
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(1);
    out.write_uint32(0);  // AuthServerIDReplicated
    out.write_sip(2);
    out.write_bit(1);  // bReplicateMovement
    out.write_sip(7);
    const auto movement = NpcEmitter::rep_movement(m.x_cm, m.y_cm, m.z_cm, m.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    out.write_sip(16);  // Role
    out.write_bits(2, 3);
    out.write_bits(0x840, 12);  // every plain actor's twelve bits (docs/embersprings.md)
    for (uint32_t i = 0; i < 4; ++i) {
        out.write_sip(19 + i);
        out.write_uint32(m.mailbox_guid[i]);
    }
    out.write_sip(0);
    return out;
}

BunchWriter MailboxEmitter::interactable_state(const MailboxPlacement& m, const CraftingStationMaps& maps) {
    using protocol::emit::NpcInteractableCodec;
    check(m);
    BunchWriter out;
    out.write_bit(0);  // no checksum
    // No h3, no h5. h14: the four-entry array with input 0's PID alone (leaf 6).
    out.write_sip(NpcInteractableCodec::kInteractionInputData);
    out.write_uint16(NpcInteractableCodec::kInputCount);
    out.write_sip(kZone * NpcInteractableCodec::kInputStride + NpcInteractableCodec::kInputGuid);
    out.write_uint64(m.input);
    out.write_sip(0);  // end of the array
    // h15: CurrentState PublicInteraction on the four inputs, the 80-bit form (both retail opens).
    CraftingStationEmitter::write_input_states(out, CraftingStationEmitter::four_public_states());
    out.write_sip(0);  // end of the rep layout
    protocol::emit::StateMap map;
    map.array_key = maps.array_key;
    if (maps.viewer) map.items.push_back({maps.replication_id, static_cast<int64_t>(kZone), {{*maps.viewer, true}}});
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractVisibleStateMap, map);
    NpcInteractableCodec::write_state_map(out, protocol::emit::GuidBoolMapCodec::kInteractGameplayStateMap, map);
    return out;
}

BunchWriter MailboxEmitter::build_payload(const MailboxPlacement& m, const CraftingStationMaps& maps, size_t& split,
                                          bool with_exports) {
    check(m);
    const auto dot = m.class_path.rfind('.');
    const auto package = m.class_path.substr(0, dot);
    const auto cdo = "Default__" + m.class_path.substr(dot + 1);
    const uint64_t cdo_id = m.class_default_id ? m.class_default_id : NpcEmitter::asset_object_id(cdo + "@" + package);
    BunchWriter payload;
    split = 0;
    if (with_exports) {
        const uint64_t package_id = m.class_package_id ? m.class_package_id : NpcEmitter::asset_object_id(package);
        // The class default object with its package (flags 5 each, as retail's), the level, and the IC under the actor
        // (flags 7 with its checksum, the outer the actor's GUID with flags 6: retail's export of "Interactable").
        std::vector<ExportEntry> exports;
        ExportEntry class_entry = NpcEmitter::asset_entry(
            {cdo.c_str(), cdo_id, m.class_checksum, /*has_checksum=*/true, /*no_load=*/false});
        class_entry.outer = std::make_unique<ExportEntry>(
            NpcEmitter::asset_entry({package.c_str(), package_id, 0, /*has_checksum=*/true, /*no_load=*/false}));
        exports.push_back(std::move(class_entry));
        exports.push_back(NpcEmitter::level_export());
        exports.push_back(ExportEntry::subobject(interactable(m.actor), m.actor, kInteractablePath, kInteractableChecksum));
        PackageMapExporter::write_export_section(payload, exports);
        split = payload.bit_pos();
    }

    write_intrepid_guid(payload, m.actor);
    write_intrepid_guid(payload, {cdo_id, 0, 0});  // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, m.x_cm, m.y_cm, m.z_cm, m.yaw_deg);

    const BunchWriter actor = actor_state(m);
    payload.write_bit(1);  // a rep layout stream
    payload.write_bit(1);  // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());

    const BunchWriter ic = interactable_state(m, maps);
    payload.write_bit(1);  // rep layout
    payload.write_bit(0);  // a sub-object
    write_intrepid_guid(payload, interactable(m.actor));
    payload.write_bit(1);  // stably named
    payload.write_sip(ic.bit_pos());
    payload.write_bit_range(ic.data(), 0, ic.bit_pos());
    return payload;
}

std::vector<BunchWriter> MailboxEmitter::build_open(const MailboxPlacement& m, uint32_t channel, uint32_t ch_sequence,
                                                    const CraftingStationMaps& maps, bool with_exports) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid mailbox channel");
    size_t split = 0;
    const auto payload = build_payload(m, maps, split, with_exports);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
