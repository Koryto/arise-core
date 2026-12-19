// ============================================================================
//  net/emitters/emberspring_emitter.cpp -- see emberspring_emitter.h and
//  docs/embersprings.md for the wire layout and where each bit comes from.
// ============================================================================
#include "net/emitters/emberspring_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/guid_bool_map_codec.h"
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

// The InteractableComponent's stream, 442 bits, verbatim from capture 244
// f149 (payload bits 1074-1515 of the open). Byte for byte the same in 316
// f32; 283 f13 and 241 f3516 differ only in bits 62-63, capture 15's
// Wildport shrine only in bit 62 -- the top of InputEffectStatuses[0]'s
// status word, which is the viewer's, not the shrine's. The captures that
// run longer (238: 42292 bits, 241: 42292, 15: 7076) are this stream with
// the two per-viewer fast maps after bit 442. The live open sends one viewer
// through GuidBoolMapCodec below (docs/embersprings.md, "F prompt").
constexpr uint8_t kInteractable[] = {
    0x0c, 0x08, 0x00, 0x04, 0x08, 0x00, 0x00, 0x00, 0x08, 0x1a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x70,
    0x10, 0x00, 0x30, 0x00, 0x00, 0x30, 0x6c, 0xa1, 0x99, 0xa7, 0x50, 0x01, 0x78, 0x10, 0x00, 0x08,
    0x84, 0x42, 0x48, 0x84, 0x46, 0x00, 0x00, 0x00,
};

void check(const EmberspringPlacement& shrine) {
    if (!shrine.actor.ObjectId || (shrine.actor.ObjectId & 1))
        throw std::invalid_argument("an Emberspring needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {shrine.x_cm, shrine.y_cm, shrine.z_cm, shrine.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("an Emberspring needs a finite transform inside the world");
    if (!shrine.attune_record)
        throw std::invalid_argument("an Emberspring needs its table-19 attune record");
}

} // namespace

FIntrepidNetworkGUID EmberspringEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}

std::array<uint32_t, 4> EmberspringEmitter::spawner_guid_for(uint64_t attune_record) {
    // SplitMix64 over the record: stable across restarts, so a client that
    // keys anything on it sees the same shrine every session.
    std::array<uint32_t, 4> guid{};
    uint64_t state = attune_record;
    for (size_t i = 0; i < 4; i += 2) {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= z >> 31;
        guid[i] = static_cast<uint32_t>(z);
        guid[i + 1] = static_cast<uint32_t>(z >> 32);
    }
    if (!(guid[0] | guid[1] | guid[2] | guid[3])) guid[0] = 1;
    return guid;
}

BunchWriter EmberspringEmitter::actor_state(const EmberspringPlacement& shrine) {
    check(shrine);
    // Handles from the client's own class registration (tools/re/
    // class_registration.py handles AttuneRecordId bEventInactive SpawnerGuid
    // SiegeTeamType): AActor's eighteen commands, then bEventInactive 19,
    // SpawnerGuid 20-23 (an FGuid is four), SiegeTeamType 24, and
    // AttuneRecordId 25-27 (Guid, TypeId, Name). Bit positions below are
    // those of capture 238 f571's 419-bit actor block.
    BunchWriter out;
    out.write_bit(0);                             // bit 0: no checksum
    out.write_sip(1);                             // bits 1-8
    out.write_uint32(0);                          // AuthServerIDReplicated, bits 9-40
    out.write_sip(2);                             // bits 41-48
    out.write_bit(1);                             // bReplicateMovement, bit 49
    out.write_sip(7);                             // bits 50-57
    // ReplicatedMovement, bits 58-156: a plain actor's whole centimetres.
    const auto movement = NpcEmitter::rep_movement(shrine.x_cm, shrine.y_cm, shrine.z_cm, shrine.yaw_deg, 0, 0, 0,
                                                   NpcEmitter::LocationPrecision::RoundWholeNumber);
    out.write_bit_range(movement.data(), 0, movement.bit_pos());
    // rep_movement leaves off the field's last bit, bRepAcceleration, which
    // is written here clear. After it comes the role pair every plain actor
    // carries (docs/embersprings.md, "Correction (2026-09-26)").
    out.write_bit(0);                             // bRepAcceleration, bit 156
    out.write_sip(8);                             // RemoteRole, bits 157-164
    out.write_bits(1, 3);                         // ROLE_SimulatedProxy on the client, 165-167
    out.write_sip(16);                            // Role, bits 168-175
    out.write_bits(4, 3);                         // ROLE_Authority, 176-178
    // bEventInactive (19) stays at its default and is not sent.
    for (uint32_t i = 0; i < 4; ++i) {            // SpawnerGuid.A-D, bits 179-338
        out.write_sip(20 + i);
        out.write_uint32(shrine.spawner_guid[i]);
    }
    // SiegeTeamType (24) stays at its default and is not sent.
    out.write_sip(25);                            // AttuneRecordId.Guid, bits 339-346
    out.write_uint64(shrine.attune_record);       // bits 347-410
    // TypeId and Name are the class default's: the attune table and None.
    out.write_sip(0);                             // bits 411-418
    return out;
}

BunchWriter EmberspringEmitter::interactable_state(const std::optional<std::array<uint32_t, 4>>& viewer_guid) {
    BunchWriter out;
    out.write_bit_range(kInteractable, 0, kInteractableBits);
    if (viewer_guid) protocol::emit::GuidBoolMapCodec::append_guid_bool_maps(out, kShrineZone, {*viewer_guid});
    return out;
}

std::vector<BunchWriter> EmberspringEmitter::build_open(const EmberspringPlacement& shrine,
                                                        uint32_t channel, uint32_t ch_sequence,
                                                        const std::optional<std::array<uint32_t, 4>>& viewer_guid) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid Emberspring channel");
    check(shrine);
    const FIntrepidNetworkGUID component = interactable(shrine.actor);
    // bHasNetworkChecksum is set on all five captured asset entries, even
    // where the checksum is zero: the class package's, and the level's
    // three (NpcEmitter::level_export, the level every world actor names).
    std::vector<ExportEntry> exports;
    ExportEntry cdo = NpcEmitter::asset_entry(
        {kClassDefault, kClassDefaultId, kClassDefaultChecksum, /*has_checksum=*/true, /*no_load=*/false});
    cdo.outer = std::make_unique<ExportEntry>(
        NpcEmitter::asset_entry({kClassPackage, kClassPackageId, 0, /*has_checksum=*/true, /*no_load=*/false}));
    exports.push_back(std::move(cdo));
    exports.push_back(NpcEmitter::level_export());

    // Stably named: the client finds it by name under the actor, so the
    // outer is the actor's GUID with no path -- flags 0x06 as captured,
    // the same shape as a creature's components.
    exports.push_back(ExportEntry::subobject(component, shrine.actor, "InteractableComponent", kInteractableChecksum));
    BunchWriter payload;
    PackageMapExporter::write_export_section(payload, exports);
    const size_t split = payload.bit_pos();

    write_intrepid_guid(payload, shrine.actor);
    write_intrepid_guid(payload, {kClassDefaultId, 0, 0}); // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    NpcEmitter::write_spawn_transform(payload, shrine.x_cm, shrine.y_cm, shrine.z_cm, shrine.yaw_deg);

    const BunchWriter actor = actor_state(shrine);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(1);                                   // the channel's actor itself
    payload.write_sip(actor.bit_pos());
    payload.write_bit_range(actor.data(), 0, actor.bit_pos());

    const BunchWriter state = interactable_state(viewer_guid);
    payload.write_bit(1);                                   // a rep layout stream
    payload.write_bit(0);                                   // addressed to a sub-object
    write_intrepid_guid(payload, component);
    payload.write_bit(1);                                   // stably named, exported above
    payload.write_sip(state.bit_pos());
    payload.write_bit_range(state.data(), 0, state.bit_pos());
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}} // namespace aoc::net
